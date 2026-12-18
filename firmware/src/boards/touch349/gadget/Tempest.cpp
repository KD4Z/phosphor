#ifdef BOARD_TOUCH349

#include "Tempest.h"
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <esp_sntp.h>
#include <time.h>

#include "Settings.h"
#include "../../../core/Https.h"
#include "../../../core/state.h"

using namespace tempest;

#define HOST "https://swd.weatherflow.com/swd/rest/"
#define OBS_MS (60 * 1000UL)
#define FORECAST_MS (30 * 60 * 1000UL)
#define YEAR_MS (6 * 60 * 60 * 1000UL)  // the statistics answer holds every day since the station started: not often
#define BACKOFF_MAX_MS (2 * 60 * 1000UL)
#define LOW_HEAP_WAIT_MS (15 * 1000UL)
// The TLS buffers live in PSRAM (TlsPsram); what still comes from internal RAM (sockets, the task) fits in much less than
// the 38 KB the update check asks for, which the idle board with the radio on does not have (about 23 KB free).
#define MIN_FREE_HEAP 14000
#define SNTP_WAIT_MS (30 * 1000UL)
#define HISTORY_S (24 * 3600UL)

static SemaphoreHandle_t mx = nullptr;
static TaskHandle_t task = nullptr;
static TempestNow cur;
static TrendRing ring;
static uint32_t fc_t[ForecastReader::HOURS];
static int16_t fc_temp[ForecastReader::HOURS];
static int fc_n = 0;
static uint32_t rev = 1;

static volatile bool want_stations = false, busy = false;
static Station found[StationsReader::MAX];
static int found_n = 0;
static int last_code = 0;

static const char *const UNITS = "units_temp=c&units_wind=mps&units_pressure=mb&units_precip=mm&units_distance=km";

// A sink for HTTPClient::writeToStream, which also undoes chunked transfer coding: every piece goes to the scanner.
class ScanSink : public Stream {
 public:
  typedef void (*Feed)(void *, const char *, size_t);
  ScanSink(Feed f, void *u) : feed_(f), user_(u) {}
  size_t write(const uint8_t *b, size_t n) override
  {
    feed_(user_, (const char *)b, n);
    return n;
  }
  size_t write(uint8_t c) override { return write(&c, 1); }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }

 private:
  Feed feed_;
  void *user_;
};

// GET path (after HOST) with the token as a Bearer header (never in the URL, never logged). Returns the HTTP status, or
// the HTTPClient error (negative).
static int get(const String &path, ScanSink::Feed feed, void *user)
{
  String token = settings::tempestToken();
  if (!token.length()) return -1;
  int code;
  TlsPsram psram;  // freed last: the TLS client below must be gone before the allocator is put back
  WiFiClientSecure client;
  client.setInsecure();  // the answer is weather; the token only ever goes to the compiled-in host
  client.setTimeout(8);
  HTTPClient http;
  http.setTimeout(8000);
  http.setConnectTimeout(8000);
  http.useHTTP10(true);  // no chunked coding, no keep-alive
  if (!http.begin(client, String(HOST) + path)) return -1;
  http.addHeader("Authorization", "Bearer " + token);
  code = http.GET();
  if (code == 200) {
    ScanSink sink(feed, user);
    http.writeToStream(&sink);
  } else {
    char why[80] = "";
    if (code < 0) client.lastError(why, sizeof(why));  // the TLS / socket reason behind -1
    Serial.printf("tempest: HTTP %d (%s, heap %u, rssi %d) for %s\n", code, why, (unsigned)ESP.getFreeHeap(), (int)WiFi.RSSI(), path.substring(0, path.indexOf('?') < 0 ? path.length() : path.indexOf('?')).c_str());
  }
  http.end();
  return code;
}

static void setCode(int code)
{
  last_code = code;
  xSemaphoreTake(mx, portMAX_DELAY);
  cur.code = code;
  xSemaphoreGive(mx);
}

static bool lookupStations()
{
  StationsReader *r = new StationsReader();
  int code = get("stations", [](void *u, const char *p, size_t n) { ((StationsReader *)u)->feed(p, n); }, r);
  setCode(code);
  bool ok = code == 200 && r->n > 0;
  if (ok) {
    xSemaphoreTake(mx, portMAX_DELAY);
    found_n = r->n;
    for (int i = 0; i < r->n; i++) found[i] = r->list[i];
    xSemaphoreGive(mx);
  }
  delete r;
  return ok;
}

static void addToTrend(void *, uint32_t epoch, int tenths)
{
  xSemaphoreTake(mx, portMAX_DELAY);
  ring.add(epoch, tenths);
  xSemaphoreGive(mx);
}

static bool fetchHistory(uint32_t device)
{
  time_t now = time(nullptr);
  struct Ctx { HistoryReader r; Ctx() : r(addToTrend, nullptr) {} } *c = new Ctx();
  int code = get("observations/device/" + String(device) + "?time_start=" + String((uint32_t)(now - HISTORY_S)) + "&time_end=" + String((uint32_t)now),
                 [](void *u, const char *p, size_t n) { ((Ctx *)u)->r.feed(p, n); }, c);
  int rows = c->r.rows;
  delete c;
  if (code != 200) setCode(code);
  Serial.printf("tempest: history %d (%d rows)\n", code, rows);
  return code == 200;
}

static bool fetchObs()
{
  ObsReader *r = new ObsReader();
  int code = get("observations/station/" + String(settings::tempestStation()), [](void *u, const char *p, size_t n) { ((ObsReader *)u)->feed(p, n); }, r);
  bool ok = code == 200 && r->ok();
  if (ok) {
    const Now &n = r->now;
    xSemaphoreTake(mx, portMAX_DELAY);
    int8_t tt = 0;
    if (cur.valid && n.epoch != cur.obs_epoch) {
      int a = (int)lroundf(cur.temp * 10.0f), b = (int)lroundf(n.temp * 10.0f);
      if (b != a) tt = b > a ? 1 : -1, cur.temp_still = 0;
      else if (cur.temp_still < 255 && ++cur.temp_still < 3) tt = cur.temp_trend;  // blank after 3 unchanged updates
    } else if (cur.valid) tt = cur.temp_trend;  // same reading again: keep the answer
    cur.temp_trend = tt;
    cur.valid = true;
    cur.obs_epoch = n.epoch;
    cur.fetched_ms = millis();
    cur.temp = n.temp, cur.feels = n.feels, cur.dew = n.dew, cur.humidity = n.humidity;
    cur.wind = n.wind, cur.gust = n.gust, cur.press = n.press, cur.wind_dir = n.wind_dir, cur.press_trend = n.press_trend;
    cur.rain_day = n.rain_day, cur.rain_hour = n.rain_hour, cur.rain_yday = n.rain_yday;
    cur.code = code;
    if (n.epoch) ring.add(n.epoch, (int)lroundf(n.temp * 10.0f));
    rev++;
    xSemaphoreGive(mx);
    last_code = code;
    state.dirty = true;
  } else {
    setCode(code == 200 ? -2 : code);  // 200 without a temperature: not a station answer
  }
  delete r;
  return ok;
}

static bool fetchYear()
{
  YearReader *r = new YearReader();
  int code = get("stats/station/" + String(settings::tempestStation()), [](void *u, const char *p, size_t n) { ((YearReader *)u)->feed(p, n); }, r);
  bool ok = code == 200 && r->ok();
  if (ok) {
    xSemaphoreTake(mx, portMAX_DELAY);
    cur.rain_year = r->sum;
    cur.has_year = true;
    rev++;
    xSemaphoreGive(mx);
  }
  Serial.printf("tempest: year %d (%d days, %.1f mm)\n", code, r->rows, r->sum);
  delete r;
  return ok;
}

static bool fetchForecast()
{
  ForecastReader *r = new ForecastReader();
  int code = get("better_forecast?station_id=" + String(settings::tempestStation()) + "&" + UNITS,
                 [](void *u, const char *p, size_t n) { ((ForecastReader *)u)->feed(p, n); }, r);
  bool ok = code == 200 && r->n > 0;
  if (ok) {
    xSemaphoreTake(mx, portMAX_DELAY);
    fc_n = r->n;
    for (int i = 0; i < r->n; i++) fc_t[i] = r->t[i], fc_temp[i] = r->temp[i];
    cur.has_day = r->has_day;
    cur.hi = r->hi, cur.lo = r->lo;
    cur.rain_chance = r->rainChance();
    rev++;
    xSemaphoreGive(mx);
  }
  delete r;
  return ok;
}

// Waits up to ms; returns early on new settings (version changes) or a command from the settings page.
static void pause(uint32_t ms, uint32_t ver)
{
  for (uint32_t t0 = millis(); millis() - t0 < ms && settings::version() == ver && !want_stations;) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
}

static void tempestTask(void *)
{
  // Same wait as the weather task: the first DNS lookup must not collide with SNTP's.
  for (uint32_t t0 = millis(); sntp_get_sync_status() != SNTP_SYNC_STATUS_COMPLETED && millis() - t0 < SNTP_WAIT_MS;) delay(500);
  uint32_t reset_for = 0, forecast_at = 0, year_at = 0, backoff = OBS_MS;
  bool have_forecast = false, hist_done = false, have_year = false;
  int hist_tries = 0;
  for (;;) {
    uint32_t ver = settings::version();
    if (WiFi.status() != WL_CONNECTED || (!settings::tempestConfigured() && !want_stations)) {
      pause(2000, ver);
      continue;
    }
    if (ESP.getFreeHeap() < MIN_FREE_HEAP) {
      Serial.printf("tempest: waiting, free heap %u B\n", (unsigned)ESP.getFreeHeap());
      pause(LOW_HEAP_WAIT_MS, ver);
      continue;
    }
    if (want_stations) {
      busy = true;
      lookupStations();
      want_stations = false;
      busy = false;
      continue;
    }
    uint32_t station = settings::tempestStation();
    if (!station) {
      pause(2000, ver);
      continue;
    }
    if (station != reset_for) {  // new station: forget the old one's numbers
      xSemaphoreTake(mx, portMAX_DELAY);
      cur = TempestNow();
      ring.clear();
      fc_n = 0;
      rev++;
      xSemaphoreGive(mx);
      reset_for = station;
      have_forecast = hist_done = have_year = false;
      hist_tries = 0;
    }
    if (!hist_done && hist_tries++ < 3) {  // backfill the trend; a few tries (a bad token or a station without a Tempest gives up)
      uint32_t device = settings::tempestDevice();
      if (!device && lookupStations()) {  // typed the station id by hand: find its Tempest
        xSemaphoreTake(mx, portMAX_DELAY);
        for (int i = 0; i < found_n; i++)
          if (found[i].id == station) device = found[i].device;
        xSemaphoreGive(mx);
      }
      hist_done = device && fetchHistory(device);
    }
    bool ok = fetchObs();
    if (!ok && last_code < 0) {  // connection failed: once more shortly, before the longer wait
      pause(5000, ver);
      ok = fetchObs();
    }
    if (ok && (!have_forecast || millis() - forecast_at >= FORECAST_MS)) {
      forecast_at = millis();
      have_forecast = fetchForecast();
      if (!have_forecast) forecast_at = millis() - FORECAST_MS + 60000;  // again in a minute
    }
    if (ok && (!have_year || millis() - year_at >= YEAR_MS)) {
      year_at = millis();
      have_year = fetchYear();
      if (!have_year) year_at = millis() - YEAR_MS + 10 * 60000UL;  // again in ten minutes
    }
    backoff = ok ? OBS_MS : min(backoff * 2, BACKOFF_MAX_MS);  // 60 s, then 2 minutes at most (the weak Wi-Fi of a desk drops out for a while)
    pause(backoff, ver);
  }
}

void Tempest_Begin()
{
  mx = xSemaphoreCreateMutex();
  // The TLS client wants a big stack, and the internal RAM (about 8 KB free once the radio, the microphone and the page
  // code are in) cannot spare it: the stack lives in PSRAM, only the task control block (static) is internal.
  static StaticTask_t tcb;
  const uint32_t words = 16384 / sizeof(StackType_t);
  StackType_t *stack = (StackType_t *)heap_caps_malloc(words * sizeof(StackType_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (stack) task = xTaskCreateStaticPinnedToCore(tempestTask, "tempest", words, nullptr, 1, stack, &tcb, 0);
  else Serial.println("tempest: no PSRAM for the task stack");
}

// Review aid: /cmd name=tempest arg=sim-temp+ | sim-temp- | sim-press+ | sim-press- | sim-still | sim-off
// shifts what the page shows (not what is fetched) and sets the arrows from the last step.
static bool sim = false;
static float sim_t = 0, sim_p = 0;
static int8_t sim_tt = 0, sim_pt = 0;

TempestNow Tempest_Get()
{
  if (!mx) return TempestNow();
  xSemaphoreTake(mx, portMAX_DELAY);
  TempestNow n = cur;
  xSemaphoreGive(mx);
  if (sim) {
    n.temp += sim_t, n.feels += sim_t, n.press += sim_p;
    n.temp_trend = sim_tt, n.press_trend = sim_pt;
  }
  return n;
}

TempestTrend Tempest_Trend()
{
  TempestTrend t;
  for (int i = 0; i < TREND_N; i++) t.past[i] = t.fut[i] = NO_DATA;
  if (!mx) return t;
  uint32_t now = (uint32_t)time(nullptr);
  xSemaphoreTake(mx, portMAX_DELAY);
  if (now > 1700000000UL) {  // the clock has been set
    t.npast = ring.out(now, t.past);
    // The hourly forecast starts at the next full hour: begin the line at the current reading, or the columns up to
    // that hour would be blank right of the "now" line.
    uint32_t pt[ForecastReader::HOURS + 1];
    int16_t pv[ForecastReader::HOURS + 1];
    int np = 0;
    if (cur.valid) pt[np] = now, pv[np++] = (int16_t)lroundf(cur.temp * 10.0f);
    for (int i = 0; i < fc_n; i++)
      if (fc_t[i] > now && fc_temp[i] != NO_DATA) pt[np] = fc_t[i], pv[np++] = fc_temp[i];
    t.nfut = interpolate(pt, pv, np, now, t.fut);
  }
  t.rev = rev + (now / TREND_STEP_S);  // a new half hour moves the picture too
  xSemaphoreGive(mx);
  return t;
}

static String clean(const char *s)
{
  String o;
  for (; *s; s++)
    if (*s != '"' && *s != '\\' && (uint8_t)*s >= 32) o += *s;
  return o;
}

String Tempest_Command(const String &arg)
{
  if (!mx) return "{\"error\":\"not started\"}";
  if (arg.startsWith("sim-")) {
    String a = arg.substring(4);
    if (a == "off") sim = false, sim_t = sim_p = 0, sim_tt = sim_pt = 0;
    else {
      sim = true;
      if (a == "temp+") sim_t += 0.5f, sim_tt = 1;
      else if (a == "temp-") sim_t -= 0.5f, sim_tt = -1;
      else if (a == "press+") sim_p += 1.0f, sim_pt = 1;
      else if (a == "press-") sim_p -= 1.0f, sim_pt = -1;
      else if (a == "still") sim_tt = sim_pt = 0;
      else return "{\"error\":\"sim-temp+ | sim-temp- | sim-press+ | sim-press- | sim-still | sim-off\"}";
    }
    state.dirty = true;
    return "{\"sim\":" + String(sim ? "true" : "false") + ",\"temp_offset\":" + String(sim_t, 1) + ",\"press_offset\":" + String(sim_p, 1) + "}";
  }
  if (arg == "stations") {
    if (!settings::tempestToken().length()) return "{\"error\":\"save the token first\"}";
    busy = true;
    want_stations = true;
    if (task) xTaskNotifyGive(task);
  } else if (arg != "status") {
    return "{\"error\":\"stations | status\"}";
  }
  TempestNow n = Tempest_Get();
  String out = "{\"configured\":" + String(settings::tempestConfigured() ? "true" : "false") +
               ",\"token_set\":" + (settings::tempestToken().length() ? "true" : "false") +
               ",\"ok\":" + (n.valid && n.code == 200 ? "true" : "false") + ",\"code\":" + String(n.code ? n.code : last_code) +
               ",\"age\":" + (n.valid ? String((millis() - n.fetched_ms) / 1000) : String(-1)) +
               ",\"busy\":" + (busy ? "true" : "false") + ",\"stations\":[";
  xSemaphoreTake(mx, portMAX_DELAY);
  for (int i = 0; i < found_n; i++)
    out += String(i ? "," : "") + "{\"id\":" + String(found[i].id) + ",\"name\":\"" + clean(found[i].name) + "\",\"device_id\":" + String(found[i].device) + "}";
  xSemaphoreGive(mx);
  return out + "]}";
}

#endif
