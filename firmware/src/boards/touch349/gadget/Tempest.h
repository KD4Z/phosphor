#pragma once

// The owner's Tempest weather station (WeatherFlow, swd.weatherflow.com over HTTPS): current readings every minute,
// a 24 h hourly forecast every 30 minutes and, once after boot, the last 24 h of the station's own temperature for the
// trend. Fetched in a background task. Values are metric (C, m/s, hPa, mm); the page converts them for the unit setting.
// Parsing is in TempestParse.h (host-tested).

#include <Arduino.h>
#include "TempestParse.h"

struct TempestNow {
  bool valid = false;
  uint32_t obs_epoch = 0;   // when the station took the reading
  uint32_t fetched_ms = 0;  // millis() of the fetch that brought it
  float temp = 0, feels = 0, dew = 0, humidity = 0, wind = 0, gust = 0, press = 0;
  int wind_dir = 0;         // degrees the wind blows from
  uint8_t temp_still = 0;   // updates in a row with the same temperature
  int8_t temp_trend = 0;    // -1 colder, 0 unchanged, 1 warmer than the previous reading
  int8_t press_trend = 0;   // -1 falling, 0 steady, 1 rising
  float rain_day = 0, rain_hour = 0, rain_yday = 0;
  float rain_year = 0;      // mm since 1 January (from the station statistics)
  bool has_year = false;
  bool has_day = false;     // hi / lo / rain_chance known (forecast)
  float hi = 0, lo = 0;
  int rain_chance = -1;     // % in the next hours, -1 = not known
  int code = 0;             // HTTP status of the last request (401/403 = bad token, negative = no connection)
};

struct TempestTrend {
  int16_t past[tempest::TREND_N];  // tenths of a degree C, oldest first, last = now; NO_DATA = nothing
  int16_t fut[tempest::TREND_N];   // from now on, 30 minute steps
  int npast = 0, nfut = 0;
  uint32_t rev = 0;                // changes whenever the data does
};

void Tempest_Begin();
TempestNow Tempest_Get();
TempestTrend Tempest_Trend();
// Settings page: "stations" starts a lookup with the saved token, "status" reports (JSON, with the list found).
String Tempest_Command(const String &arg);
