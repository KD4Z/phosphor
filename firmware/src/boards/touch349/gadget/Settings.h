#pragma once

// User settings of the desk gadget, kept in a small text file on the board's flash (LittleFS on the "ffat"
// partition) and edited from a phone at http://<name>.local/settings. Nothing here needs a rebuild: city, language,
// clock style, pomodoro lengths and the whole radio list.
//
// File format, one setting per line (the same text is what GET /api/settings returns and POST /api/settings takes):
//   city=Lisbon
//   lat=38.7167
//   lon=-9.1333
//   lang=tr                 tr | en
//   h24=1                   24-hour clock
//   unit=c                  c | f, temperatures (and wind in mph with f)
//   saver=0                 battery saver: 0 = below 20 % | 1 = always | 2 = never
//   days=135                days the alarm rings on, 1 = Monday .. 7 = Sunday; empty = the bell's own steps only
//   focus=25  short=5  long=15   pomodoro minutes
//   hide=radio,snow         pages left out of the swipe ring (clock and settings cannot be hidden)
//   tempest_token=...       Tempest station: personal access token (GET /api/settings leaves it blank and adds
//                           tempest_token_set=1; on POST blank keeps the stored one, "-" clears it)
//   tempest_station=12345   station id | tempest_device=67890 its Tempest device id | tempest_name=Back yard
//   group=80S|80s           radio button label (up to 6 letters) | full genre name; order = button order
//   station=0|Heart 80s|http://...   group index | name | stream URL (MP3 or AAC over HTTP/HTTPS)

#include <Arduino.h>

struct RadioGroup {
  String key;   // on the preset button
  String name;  // above the station name
};

struct RadioStation {
  uint8_t group;
  String name;
  String url;
};

namespace settings {

constexpr int MAX_GROUPS = 7;
constexpr int MAX_STATIONS = 60;

void begin();                                // mount the file system, load the file or the defaults
String text();                               // all settings in the file format
bool apply(const String &body, String &err); // parse, check, save, take effect
uint32_t version();                          // goes up on every apply (weather refetches, radio reloads)

bool tr();  // Turkish texts on screen, else English
bool h24();
bool fahrenheit();
// Night dim: 0 = off, 1 = 22:00-07:00, 2 = 23:00-07:00, 3 = 00:00-08:00. The screen goes down to NIGHT_DIM_PCT.
constexpr int NIGHT_MODES = 4;
constexpr int NIGHT_DIM_PCT = 15;
int nightMode();
bool nightWindow(int mode, int &start_min, int &end_min);  // false for "off"
// Battery saver: less light, fewer frames, a slower processor. Low = by itself when the battery runs low.
enum class Saver : uint8_t { Low, On, Off };
constexpr int SAVER_MODES = 3;
Saver saver();
uint8_t alarmDays();  // days picked for the alarm, bit 0 = Monday; 0 = none picked
String city();
// Pages hidden from the ring, by page key ("radio", "snow", ...), as the comma list of the file.
bool pageHidden(const char *key);
String hiddenPages();
// Tempest weather station (the Tempest page): ids are 0 when not set.
String tempestToken();
uint32_t tempestStation();
uint32_t tempestDevice();
String tempestName();
bool tempestConfigured();  // token and station set
float lat();
float lon();
int focusMin();
int shortMin();
int longMin();

int groupCount();
const RadioGroup &group(int i);
int stationCount();
const RadioStation &station(int i);

// UTC offset reported by the weather service for the chosen city; sets the clock's time zone.
void setUtcOffset(int seconds);
void tick();  // main loop: applies a new time zone

}  // namespace settings

// The /settings page (SettingsPage.cpp).
extern const char SETTINGS_PAGE[];

// Pick the text for the current language.
inline const char *L(const char *en, const char *tr) { return settings::tr() ? tr : en; }
