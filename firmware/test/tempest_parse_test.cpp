// Host test of the Tempest page's parsing (TempestParse.h). Build and run:
//   g++ -std=c++11 -O2 -Wall -o /tmp/tempest_parse_test firmware/test/tempest_parse_test.cpp && /tmp/tempest_parse_test
// The samples follow the WeatherFlow API documentation (swd.weatherflow.com); replace them with saved live answers
// when a token is at hand, the test then checks the real field names.

#include <stdio.h>
#include <string>
#include <vector>
#include "../src/boards/touch349/gadget/TempestParse.h"

using namespace tempest;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b) CHECK(fabsf((float)(a) - (float)(b)) < 0.01f)

static const char *STATIONS =
  "{\"stations\":[{\"location_id\":1,\"station_id\":12345,\"name\":\"Back yard\",\"public_name\":\"Back yard\","
  "\"latitude\":41.0,\"devices\":[{\"device_id\":111,\"serial_number\":\"HB-0001\",\"device_meta\":{\"agl\":1.8,\"name\":\"HB-0001\"},\"device_type\":\"HB\"},"
  "{\"device_id\":67890,\"device_meta\":{\"agl\":2.0,\"name\":\"ST-0002\"},\"device_type\":\"ST\",\"firmware_revision\":\"156\"}],"
  "\"station_meta\":{\"share_with_wf\":true,\"name\":\"meta name\"}},"
  "{\"station_id\":222,\"name\":\"Cabin\",\"devices\":[{\"device_type\":\"ST\",\"device_id\":333}]}],\"status\":{\"status_code\":0,\"status_message\":\"SUCCESS\"}}";

static const char *OBS =
  "{\"elevation\":10.5,\"is_public\":true,\"obs\":[{\"air_density\":1.19,\"air_temperature\":23.4,\"barometric_pressure\":1010.2,"
  "\"brightness\":5000,\"delta_t\":4.1,\"dew_point\":15.25,\"feels_like\":24.6,\"heat_index\":23.4,\"lightning_strike_count\":0,"
  "\"precip\":0.0,\"precip_accum_last_1hr\":0.3,\"precip_accum_local_day\":2.4,\"precip_accum_local_yesterday\":5.1,"
  "\"pressure_trend\":\"rising\",\"relative_humidity\":62,\"sea_level_pressure\":1013.4,\"station_pressure\":1010.2,"
  "\"timestamp\":1700000100,\"wind_avg\":3.9,\"wind_direction\":225,\"wind_gust\":6.1,\"wind_lull\":1.0}],"
  "\"station_id\":12345,\"station_units\":{\"units_temp\":\"c\",\"units_wind\":\"mps\"},\"status\":{\"status_code\":0}}";

static std::string forecast()
{
  std::string s = "{\"current_conditions\":{\"air_temperature\":22.0,\"precip_probability\":99},\"forecast\":{\"daily\":[{\"day_num\":1,\"air_temp_high\":26.0,\"air_temp_low\":14.5,\"precip_probability\":40},"
                  "{\"air_temp_high\":99,\"air_temp_low\":-9}],\"hourly\":[";
  for (int h = 0; h < 30; h++) {
    char b[200];
    snprintf(b, sizeof(b), "%s{\"time\":%d,\"conditions\":\"Clear\",\"air_temperature\":%d.%d,\"precip_probability\":%d,\"icon\":\"clear-day\"}", h ? "," : "", 1700000000 + h * 3600, 20 + h % 5, h % 10, h == 0 ? 15 : 30);
    s += b;
  }
  return s + "]},\"status\":{\"status_code\":0}}";
}

static std::string history()
{
  std::string s = "{\"obs\":[";
  for (int m = 0; m < 3; m++) {
    char b[200];
    snprintf(b, sizeof(b), "%s[%d,0.5,1.0,2.0,3.0,%s,5.0,%s,60,1011.0]", m ? "," : "", 1700000000 + m * 60, m == 1 ? "null" : "180", m == 1 ? "null" : "21.5");
    s += b;
  }
  return s + "],\"status\":{\"status_code\":0},\"type\":\"obs_st\"}";
}

// Feed in pieces of every size 1..n so a split inside any token is tried.
template <class R>
static void feedSplit(R &r, const std::string &body, size_t piece)
{
  for (size_t i = 0; i < body.size(); i += piece) r.feed(body.data() + i, std::min(piece, body.size() - i));
}

static void testStations(size_t piece)
{
  StationsReader r;
  feedSplit(r, STATIONS, piece);
  CHECK(r.n == 2);
  CHECK(r.list[0].id == 12345);
  CHECK(!strcmp(r.list[0].name, "Back yard"));
  CHECK(r.list[0].device == 67890);  // the ST, not the hub
  CHECK(r.list[1].id == 222 && r.list[1].device == 333 && !strcmp(r.list[1].name, "Cabin"));  // device_type before device_id
}

static void testObs(size_t piece)
{
  ObsReader r;
  feedSplit(r, OBS, piece);
  const Now &n = r.now;
  CHECK(r.ok());
  NEAR(n.temp, 23.4); NEAR(n.feels, 24.6); NEAR(n.dew, 15.25); NEAR(n.humidity, 62);
  NEAR(n.wind, 3.9); NEAR(n.gust, 6.1); CHECK(n.wind_dir == 225); NEAR(n.press, 1013.4);
  CHECK(n.press_trend == 1); CHECK(n.epoch == 1700000100);
  NEAR(n.rain_day, 2.4); NEAR(n.rain_hour, 0.3); NEAR(n.rain_yday, 5.1);
}

static void testForecast(size_t piece)
{
  ForecastReader r;
  feedSplit(r, forecast(), piece);
  CHECK(r.n == ForecastReader::HOURS);  // the 25th..30th hours are ignored
  CHECK(r.t[0] == 1700000000 && r.t[23] == 1700000000 + 23 * 3600);
  CHECK(r.temp[0] == 200 && r.temp[1] == 211);
  CHECK(r.has_day); NEAR(r.hi, 26.0); NEAR(r.lo, 14.5);  // daily[0], not daily[1]
  CHECK(r.rainChance() == 15);  // hourly, not current_conditions
}

struct Collect { std::vector<std::pair<uint32_t, int>> v; };
static void collect(void *u, uint32_t e, int t) { ((Collect *)u)->v.push_back({ e, t }); }

static void testHistory(size_t piece)
{
  Collect c;
  HistoryReader r(collect, &c);
  feedSplit(r, history(), piece);
  CHECK(c.v.size() == 2);  // the null row is skipped
  CHECK(c.v[0].first == 1700000000 && c.v[0].second == 215);
  CHECK(c.v[1].first == 1700000120);
}

static std::string stats()
{
  std::string s = "{\"station_id\":22878,\"type\":\"station_stats\",\"first_ob_day_local\":\"2022-12-19\",\"last_ob_day_local\":\"2026-12-17\",\"stats_day\":[";
  const char *days[] = { "2025-12-31", "2026-01-01", "2026-06-10", "2026-12-16", "2026-12-17" };
  const char *rain[] = { "9.5", "1.5", "null", "0", "1.62907" };
  for (int i = 0; i < 5; i++) {
    s += std::string(i ? "," : "") + "[\"" + days[i] + "\",985.8,988.0,983.8,-0.1,3.8,-3.3,93,97,77,17219,116932,0,0.9,7.57,0.0,143,975,0,0.2,2.48,0.0,74,15,0,null,1062,2.6," + rain[i] + "," + rain[i] + ",49,49,1,1]";
  }
  // the other sections have the same shape and must not be counted
  return s + "],\"stats_week\":[[\"2026-12-14\",985.8,988.0,983.8,-0.1,3.8,-3.3,93,97,77,17219,116932,0,0.9,7.57,0.0,143,975,0,0.2,2.48,0.0,74,15,0,null,1062,2.6,50,50,49,49,1,1]]}";
}

static void testYear(size_t piece)
{
  YearReader r;
  feedSplit(r, stats(), piece);
  CHECK(r.ok() && r.year == 2026);
  CHECK(r.rows == 3);  // 1 Jan, 16 and 17 Dec; the 2025 row, the null and the weekly row do not count
  NEAR(r.sum, 1.5 + 0 + 1.62907);
}

static void testTrend()
{
  TrendRing t;
  uint32_t now = 1700000000;  // slot 944444 (1700000000 / 1800)
  for (int m = 0; m < 24 * 60; m++) t.add(now - m * 60, 200 + (m % 60 < 30 ? 0 : 10));
  int16_t past[TREND_N];
  CHECK(t.out(now, past) >= 48);
  CHECK(past[TREND_N - 1] != NO_DATA);
  // a new slot shifts the ring and keeps the old buckets
  int16_t before = past[TREND_N - 2];
  t.add(now + 1800, 250);
  int16_t later[TREND_N];
  t.out(now + 1800, later);
  CHECK(later[TREND_N - 3] == before);
  CHECK(later[TREND_N - 1] == 250);
  // a gap longer than the ring clears it
  t.add(now + 40 * 3600, 100);
  CHECK(t.out(now + 40 * 3600, later) == 1);
  // a late sample inside the ring lands in its slot, one outside is dropped
  TrendRing u;
  u.add(now, 100);
  u.add(now - 1800 * 10, 50);
  u.add(now - 1800 * 60, 70);
  CHECK(u.out(now, past) == 2);
  CHECK(past[TREND_N - 11] == 50);
}

static void testInterpolateScale()
{
  uint32_t t[3] = { 1000, 4600, 8200 };
  int16_t v[3] = { 100, 200, 100 };
  int16_t out[TREND_N];
  int n = interpolate(t, v, 3, 1000, out);
  CHECK(out[0] == 100 && out[2] == 200 && out[1] == 150 && out[4] == 100);
  CHECK(n == 5 && out[5] == NO_DATA);
  int16_t past[TREND_N];
  for (int i = 0; i < TREND_N; i++) past[i] = 200;
  int lo, hi;
  int16_t none[TREND_N];
  for (int i = 0; i < TREND_N; i++) none[i] = NO_DATA;
  CHECK(!scale(none, none, lo, hi));
  CHECK(scale(past, none, lo, hi) && hi - lo == 60 && lo < 200 && hi > 200);  // flat data still gets a span
  CHECK(height(200, lo, hi, 60) == 30 && height(-5000, lo, hi, 60) == 0 && height(5000, lo, hi, 60) == 60);
}

static void testUnits()
{
  NEAR(cToF(100), 212); NEAR(cToF(-40), -40); NEAR(mpsToKmh(10), 36); NEAR(mpsToMph(10), 22.369);
  NEAR(hpaToInHg(1013.25), 29.92); NEAR(mmToIn(25.4), 1.0);
  CHECK(!strcmp(compass16(0), "N") && !strcmp(compass16(359), "N") && !strcmp(compass16(11), "N") && !strcmp(compass16(12), "NNE"));
  CHECK(!strcmp(compass16(90), "E") && !strcmp(compass16(225), "SW") && !strcmp(compass16(-90), "W"));
}

int main()
{
  for (size_t piece : { (size_t)1, (size_t)2, (size_t)3, (size_t)7, (size_t)64, (size_t)100000 }) {
    testStations(piece);
    testObs(piece);
    testForecast(piece);
    testHistory(piece);
    testYear(piece);
  }
  testTrend();
  testInterpolateScale();
  testUnits();
  printf(fails ? "%d FAILED\n" : "all passed\n", fails);
  return fails != 0;
}
