#pragma once

// Pure logic of the Tempest page, free of Arduino so firmware/test/tempest_parse_test.cpp runs the same code on the host:
// an incremental JSON scanner (the WeatherFlow answers are too large to hold as a String), the readers for each call,
// the 30-minute trend ring, and unit conversion.

#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

namespace tempest {

constexpr int16_t NO_DATA = INT16_MIN;
constexpr int TREND_N = 49;  // 24 h in 30-minute steps, both ends included
constexpr int TREND_STEP_S = 1800;

// ---------------------------------------------------------------------------------------------------------------------
// Incremental scanner. Feed it the body in pieces of any size; for every scalar (number, string, true/false/null) it
// calls on_value with the member name (empty inside an array) and where in the document the value sits.
// ---------------------------------------------------------------------------------------------------------------------

class Json {
 public:
  static constexpr int MAX_DEPTH = 8, NAME_LEN = 32, VAL_LEN = 40;

  // Containers around the value, innermost first. name = the member name the container is the value of ("" for an
  // element of an array); idx = for an array, the element being read.
  struct Frame {
    bool array;
    char name[NAME_LEN];
    int idx;
  };

  typedef void (*Handler)(void *user, const Json &j, const char *key, const char *val, bool is_string);

  Json(Handler h, void *user) : handler_(h), user_(user) {}

  void feed(const char *p, size_t n)
  {
    for (size_t i = 0; i < n; i++) step(p[i]);
  }

  // Never null: past the outermost container (or deeper than MAX_DEPTH) it is an empty object frame.
  const Frame &frame(int up) const
  {
    static const Frame EMPTY = { false, "", -1 };
    int i = depth_ - 1 - up;
    return up >= 0 && i >= 0 && i < MAX_DEPTH ? stack_[i] : EMPTY;
  }
  // Name / element index of the container `up` levels out; "" / -1 when there is none.
  const char *name(int up) const { return frame(up).name; }
  int idx(int up) const { return frame(up).array ? frame(up).idx : -1; }
  bool inArray() const { return frame(0).array; }
  int depth() const { return depth_; }

 private:
  Handler handler_;
  void *user_;
  Frame stack_[MAX_DEPTH];
  int depth_ = 0;
  char key_[NAME_LEN] = "";
  bool have_key_ = false;
  bool in_str_ = false, esc_ = false, str_is_key_ = false;
  char buf_[VAL_LEN];
  int len_ = 0;
  bool in_scalar_ = false;  // a bare number / true / false / null being read

  static void copy(char *to, const char *from, size_t cap)
  {
    size_t n = strlen(from);
    if (n >= cap) n = cap - 1;
    memcpy(to, from, n);
    to[n] = 0;
  }
  void push(bool array)
  {
    // The new container is the value of the key just read (or an element of the array we are in).
    if (depth_ < MAX_DEPTH) {
      Frame &f = stack_[depth_];
      f.array = array;
      f.idx = 0;
      if (have_key_) copy(f.name, key_, NAME_LEN);
      else f.name[0] = 0;
    }
    depth_++;
    have_key_ = false;
  }
  void pop()
  {
    if (depth_ > 0) depth_--;
    have_key_ = false;
    afterValue();
  }
  void afterValue()
  {
    // an element is done: the next one of the enclosing array is next
    if (depth_ > 0 && depth_ <= MAX_DEPTH && stack_[depth_ - 1].array) stack_[depth_ - 1].idx++;
    have_key_ = false;
  }
  void emit(bool is_string)
  {
    buf_[len_] = 0;
    // the element index counts after the value, so report the value with the index it sits at
    if (handler_) handler_(user_, *this, have_key_ ? key_ : "", buf_, is_string);
    len_ = 0;
    afterValue();
  }
  void put(char c)
  {
    if (len_ < VAL_LEN - 1) buf_[len_++] = c;
  }

  void step(char c)
  {
    if (in_str_) {
      if (esc_) {
        esc_ = false;
        put(c == 'n' || c == 't' || c == 'r' ? ' ' : c);  // \uXXXX digits just pass through; names are not worth decoding
      } else if (c == '\\') {
        esc_ = true;
      } else if (c == '"') {
        in_str_ = false;
        buf_[len_] = 0;
        if (str_is_key_) {
          copy(key_, buf_, NAME_LEN);
          have_key_ = true;
          len_ = 0;
        } else {
          emit(true);
        }
      } else {
        put(c);
      }
      return;
    }
    if (in_scalar_) {
      if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E' || (c >= 'a' && c <= 'z')) {
        put(c);
        return;
      }
      in_scalar_ = false;
      emit(false);  // then handle c (a comma, bracket or space) below
    }
    switch (c) {
      case '"':
        in_str_ = true;
        len_ = 0;
        // a string is a member name when it is directly inside an object and no name is waiting for its value
        str_is_key_ = depth_ > 0 && !inArray() && !have_key_;
        break;
      case '{': push(false); break;
      case '[': push(true); break;
      case '}':
      case ']': pop(); break;
      case ',': case ':': case ' ': case '\n': case '\r': case '\t': break;
      default:
        in_scalar_ = true;
        len_ = 0;
        put(c);
        break;
    }
  }
};

// ---------------------------------------------------------------------------------------------------------------------
// Trend ring: 49 buckets of 30 minutes, slot = epoch / 1800, the newest slot last. Backfilled from the device's
// 1-minute history, then fed by the live observation.
// ---------------------------------------------------------------------------------------------------------------------

struct TrendRing {
  int32_t base = 0;  // slot of the newest bucket; 0 = empty
  int32_t sum[TREND_N];
  uint16_t cnt[TREND_N];

  TrendRing() { clear(); }
  void clear()
  {
    base = 0;
    memset(sum, 0, sizeof(sum));
    memset(cnt, 0, sizeof(cnt));
  }
  // tenths of a degree
  void add(uint32_t epoch, int tenths)
  {
    int32_t slot = (int32_t)(epoch / TREND_STEP_S);
    if (!base) base = slot;
    if (slot > base) {
      int shift = slot - base;
      if (shift >= TREND_N) {
        memset(sum, 0, sizeof(sum));
        memset(cnt, 0, sizeof(cnt));
      } else {
        memmove(sum, sum + shift, (TREND_N - shift) * sizeof(sum[0]));
        memmove(cnt, cnt + shift, (TREND_N - shift) * sizeof(cnt[0]));
        memset(sum + TREND_N - shift, 0, shift * sizeof(sum[0]));
        memset(cnt + TREND_N - shift, 0, shift * sizeof(cnt[0]));
      }
      base = slot;
    }
    int i = TREND_N - 1 - (base - slot);
    if (i < 0) return;
    sum[i] += tenths;
    cnt[i]++;
  }
  // Buckets oldest first, aligned so the last one is the slot of `now`; NO_DATA where nothing was seen.
  int out(uint32_t now, int16_t *past) const
  {
    int32_t now_slot = (int32_t)(now / TREND_STEP_S);
    int n = 0;
    for (int i = 0; i < TREND_N; i++) {
      int32_t slot = now_slot - (TREND_N - 1 - i);
      int j = TREND_N - 1 - (base - slot);
      bool ok = base && j >= 0 && j < TREND_N && cnt[j];
      past[i] = ok ? (int16_t)lroundf((float)sum[j] / cnt[j]) : NO_DATA;
      n += ok;
    }
    return n;
  }
};

// Hourly forecast points (epoch, tenths) -> 49 points at 30-minute steps from `now`, linear in between, NO_DATA outside.
inline int interpolate(const uint32_t *t, const int16_t *v, int n, uint32_t now, int16_t *out)
{
  int got = 0;
  for (int i = 0; i < TREND_N; i++) {
    uint32_t at = now + (uint32_t)i * TREND_STEP_S;
    out[i] = NO_DATA;
    for (int k = 0; k + 1 < n; k++) {
      if (at < t[k] || at > t[k + 1] || t[k + 1] == t[k]) continue;
      float f = (float)(at - t[k]) / (float)(t[k + 1] - t[k]);
      out[i] = (int16_t)lroundf(v[k] + (v[k + 1] - v[k]) * f);
      got++;
      break;
    }
  }
  return got;
}

// Vertical range for the watermark, tenths of a degree, padded and at least `min_span` wide.
inline bool scale(const int16_t *a, const int16_t *b, int &lo, int &hi, int min_span = 60)
{
  bool any = false;
  lo = 0;
  hi = 0;
  for (int k = 0; k < 2; k++)
    for (int i = 0; i < TREND_N; i++) {
      int v = (k ? b : a)[i];
      if (v == NO_DATA) continue;
      if (!any) lo = hi = v, any = true;
      lo = v < lo ? v : lo;
      hi = v > hi ? v : hi;
    }
  if (!any) return false;
  int span = hi - lo, pad = span / 8;
  lo -= pad;
  hi += pad;
  if (hi - lo < min_span) {
    int mid = (hi + lo) / 2;
    lo = mid - min_span / 2;
    hi = lo + min_span;
  }
  return true;
}

// Pixel height (0..h) of value v in [lo, hi].
inline int height(int v, int lo, int hi, int h)
{
  if (hi <= lo) return 0;
  int px = (int)lroundf((float)(v - lo) * h / (hi - lo));
  return px < 0 ? 0 : px > h ? h : px;
}

// ---------------------------------------------------------------------------------------------------------------------
// Units. The API is asked for metric (m/s, mm, hPa, degrees C) and converted here.
// ---------------------------------------------------------------------------------------------------------------------

inline float cToF(float c) { return c * 9.0f / 5.0f + 32.0f; }
inline float mpsToKmh(float v) { return v * 3.6f; }
inline float mpsToMph(float v) { return v * 2.2369363f; }
inline float hpaToInHg(float v) { return v * 0.02952998f; }
inline float mmToIn(float v) { return v / 25.4f; }

inline const char *compass16(int deg)
{
  static const char *N[] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
  deg = ((deg % 360) + 360) % 360;
  return N[(int)((deg + 11.25f) / 22.5f) % 16];
}

// ---------------------------------------------------------------------------------------------------------------------
// Readers, one per call. Each takes the stream of values from Json; reading sets `ok` once what it needs was seen.
// ---------------------------------------------------------------------------------------------------------------------

struct Station {
  uint32_t id = 0;
  uint32_t device = 0;  // the "ST" (Tempest) device
  char name[32] = "";
};

// GET /swd/rest/stations
struct StationsReader {
  static constexpr int MAX = 8;
  Station list[MAX];
  int n = 0;
  Json json;
  int cur_station = -1, cur_dev = -1;
  uint32_t pend_dev = 0;
  bool pend_dev_set = false, pend_is_st = false;

  StationsReader() : json(&StationsReader::onValue, this) {}
  void feed(const char *p, size_t len) { json.feed(p, len); }

  static void onValue(void *u, const Json &j, const char *key, const char *val, bool)
  {
    StationsReader &r = *(StationsReader *)u;
    // station level: an object in the array "stations"
    if (!strcmp(j.name(1), "stations") && !j.inArray() && j.idx(1) >= 0) {
      int s = j.idx(1);
      if (s >= MAX) return;
      if (s >= r.n) r.n = s + 1;
      if (!strcmp(key, "station_id")) r.list[s].id = (uint32_t)strtoul(val, nullptr, 10);
      else if (!strcmp(key, "name")) { size_t n = strlen(val); if (n >= sizeof(r.list[s].name)) n = sizeof(r.list[s].name) - 1; memcpy(r.list[s].name, val, n); r.list[s].name[n] = 0; }
      return;
    }
    // device level: an object in the array "devices" of a station (keys come in any order, so settle on each one)
    if (!strcmp(j.name(1), "devices") && !j.inArray() && j.idx(1) >= 0 && !strcmp(j.name(3), "stations") && j.idx(3) >= 0) {
      int s = j.idx(3), d = j.idx(1);
      if (s >= MAX) return;
      if (s != r.cur_station || d != r.cur_dev) {
        r.cur_station = s, r.cur_dev = d;
        r.pend_dev = 0, r.pend_dev_set = r.pend_is_st = false;
      }
      if (!strcmp(key, "device_id")) r.pend_dev = (uint32_t)strtoul(val, nullptr, 10), r.pend_dev_set = true;
      else if (!strcmp(key, "device_type")) r.pend_is_st = !strcmp(val, "ST");
      if (r.pend_is_st && r.pend_dev_set) r.list[s].device = r.pend_dev;
    }
  }
};

struct Now {
  bool valid = false;
  uint32_t epoch = 0;
  float temp = 0, feels = 0, dew = 0, humidity = 0, wind = 0, gust = 0, press = 0;  // metric: C, %, m/s, hPa
  int wind_dir = 0;
  int8_t press_trend = 0;  // -1 falling, 0 steady, 1 rising
  float rain_day = 0, rain_hour = 0, rain_yday = 0;  // mm
  bool has_temp = false;
};

// GET /swd/rest/observations/station/{id}: obs[0]
struct ObsReader {
  Now now;
  Json json;
  ObsReader() : json(&ObsReader::onValue, this) {}
  void feed(const char *p, size_t len) { json.feed(p, len); }
  bool ok() const { return now.has_temp; }

  static void onValue(void *u, const Json &j, const char *key, const char *val, bool is_str)
  {
    ObsReader &r = *(ObsReader *)u;
    if (strcmp(j.name(1), "obs") || j.idx(1) != 0 || j.inArray()) return;
    Now &n = r.now;
    float f = (float)atof(val);
    if (is_str) {
      if (!strcmp(key, "pressure_trend")) n.press_trend = !strcmp(val, "rising") ? 1 : !strcmp(val, "falling") ? -1 : 0;
      return;
    }
    if (!strcmp(val, "null")) return;
    if (!strcmp(key, "timestamp")) n.epoch = (uint32_t)strtoul(val, nullptr, 10);
    else if (!strcmp(key, "air_temperature")) n.temp = f, n.has_temp = true, n.valid = true;
    else if (!strcmp(key, "feels_like")) n.feels = f;
    else if (!strcmp(key, "dew_point")) n.dew = f;
    else if (!strcmp(key, "relative_humidity")) n.humidity = f;
    else if (!strcmp(key, "wind_avg")) n.wind = f;
    else if (!strcmp(key, "wind_gust")) n.gust = f;
    else if (!strcmp(key, "wind_direction")) n.wind_dir = (int)lroundf(f);
    else if (!strcmp(key, "sea_level_pressure")) n.press = f;
    else if (!strcmp(key, "pressure_trend")) n.press_trend = f > 0 ? 1 : f < 0 ? -1 : 0;
    else if (!strcmp(key, "precip_accum_local_day")) n.rain_day = f;
    else if (!strcmp(key, "precip_accum_last_1hr")) n.rain_hour = f;
    else if (!strcmp(key, "precip_accum_local_yesterday")) n.rain_yday = f;
  }
};

// GET /swd/rest/better_forecast?station_id=..: forecast.hourly[0..23] and forecast.daily[0]
struct ForecastReader {
  static constexpr int HOURS = 24;
  uint32_t t[HOURS];
  int16_t temp[HOURS];  // tenths
  int8_t rain[HOURS];   // precip_probability %, -1 unknown
  int n = 0;
  float hi = 0, lo = 0;
  bool has_day = false;
  Json json;
  ForecastReader() : json(&ForecastReader::onValue, this)
  {
    for (int i = 0; i < HOURS; i++) t[i] = 0, temp[i] = NO_DATA, rain[i] = -1;
  }
  void feed(const char *p, size_t len) { json.feed(p, len); }

  static void onValue(void *u, const Json &j, const char *key, const char *val, bool is_str)
  {
    ForecastReader &r = *(ForecastReader *)u;
    if (is_str || j.inArray() || !strcmp(val, "null")) return;
    int i = j.idx(1);
    if (!strcmp(j.name(1), "hourly") && i >= 0 && i < HOURS) {
      if (i + 1 > r.n) r.n = i + 1;
      if (!strcmp(key, "time")) r.t[i] = (uint32_t)strtoul(val, nullptr, 10);
      else if (!strcmp(key, "air_temperature")) r.temp[i] = (int16_t)lroundf((float)atof(val) * 10.0f);
      else if (!strcmp(key, "precip_probability")) r.rain[i] = (int8_t)atoi(val);
    } else if (!strcmp(j.name(1), "daily") && i == 0) {
      if (!strcmp(key, "air_temp_high")) r.hi = (float)atof(val), r.has_day = true;
      else if (!strcmp(key, "air_temp_low")) r.lo = (float)atof(val);
    }
  }
  // Rain chance now: the first hour that has one.
  int rainChance() const
  {
    for (int i = 0; i < n; i++)
      if (rain[i] >= 0) return rain[i];
    return -1;
  }
};

// GET /swd/rest/observations/device/{id}?time_start=..&time_end=..: obs[row][col], col 0 = epoch, col 7 = air temperature.
// Calls the sink for every row that has both.
struct HistoryReader {
  typedef void (*Sink)(void *user, uint32_t epoch, int tenths);
  Sink sink;
  void *user;
  Json json;
  int row = -1;
  uint32_t epoch = 0;
  bool have_epoch = false;
  int rows = 0;
  static constexpr int COL_TIME = 0, COL_TEMP = 7;

  HistoryReader(Sink s, void *u) : sink(s), user(u), json(&HistoryReader::onValue, this) {}
  void feed(const char *p, size_t len) { json.feed(p, len); }

  static void onValue(void *u, const Json &j, const char *, const char *val, bool is_str)
  {
    HistoryReader &r = *(HistoryReader *)u;
    if (is_str || !j.inArray() || strcmp(j.name(1), "obs") || j.idx(1) < 0) return;
    int row = j.idx(1), col = j.idx(0);
    if (row != r.row) r.row = row, r.have_epoch = false;
    if (!strcmp(val, "null")) return;
    if (col == COL_TIME) r.epoch = (uint32_t)strtoul(val, nullptr, 10), r.have_epoch = true;
    else if (col == COL_TEMP && r.have_epoch) {
      r.sink(r.user, r.epoch, (int)lroundf((float)atof(val) * 10.0f));
      r.rows++;
    }
  }
};

// GET /swd/rest/stats/station/{id}: the whole history as one row per day (stats_day, since the station started; also
// stats_week / _month / _year / _alltime, ignored). Row = date, then groups of avg/max/min (pressure, temperature, humidity,
// ...), the rain total of the day in mm at column 28. The sum of the rows of the newest year is the rain this year so far.
struct YearReader {
  static constexpr int COL_RAIN = 28;
  int year = 0;      // of last_ob_day_local, the newest day with data
  float sum = 0;     // mm
  int rows = 0;      // rows of that year counted
  int row = -1, row_year = 0;
  Json json;
  YearReader() : json(&YearReader::onValue, this) {}
  void feed(const char *p, size_t len) { json.feed(p, len); }
  bool ok() const { return year > 0 && rows > 0; }

  static void onValue(void *u, const Json &j, const char *key, const char *val, bool is_str)
  {
    YearReader &r = *(YearReader *)u;
    if (is_str && !j.inArray() && !strcmp(key, "last_ob_day_local")) {
      r.year = atoi(val);
      return;
    }
    if (!j.inArray() || strcmp(j.name(1), "stats_day") || j.idx(1) < 0) return;
    int col = j.idx(0), row = j.idx(1);
    if (row != r.row) r.row = row, r.row_year = 0;
    if (col == 0 && is_str) {
      r.row_year = atoi(val);
    } else if (col == COL_RAIN && !is_str && r.year > 0 && r.row_year == r.year && strcmp(val, "null")) {
      r.sum += (float)atof(val);
      r.rows++;
    }
  }
};

}  // namespace tempest
