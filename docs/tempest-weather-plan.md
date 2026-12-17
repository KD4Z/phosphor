# Tempest weather page (WeatherFlow API)

> Branch: `tempest-weather` (created from `main`, not `spl-upstream`). Note: the SPL page (commit `4b71ab4`, on `spl-upstream`) is the page-registration template mentioned below; on `main` use the Weather/Study pages as the pattern instead.

## Context

Phosphor is an ESP32-S3 desk gadget with a 640x172 bar display, drawn in four looks (VFD, C64, Amiga, 2600). Its
existing Weather page uses Open-Meteo for a city and shows only temperature, humidity, wind speed and a 3-day outlook.
The owner has a Tempest weather station and wants a second page that shows *that station's* real readings:
temperature, humidity, wind speed and direction, rainfall and barometric pressure, in a modern, creative layout:

- a temperature trend (past and forecast) as a faint watermark behind the text,
- wind direction as a small compass rose with the current speed in the centre,
- credentials and station set on the existing phone settings page, page switchable on/off like the others.

Decisions made: separate page (Open-Meteo page untouched), all four looks in v1, trend history backfilled from the
station plus a local ring buffer.

## Existing code to follow / reuse

| Need | Reuse |
|---|---|
| Page registration (ring, hide key) | `PAGES[]`, `pageInRing`, `Gadget_Draws`, `Gadget_Render`, `frameMsBase`, tap handler in [Gadget.cpp](firmware/src/boards/touch349/gadget/Gadget.cpp); `Mode` enum in [state.h](firmware/src/core/state.h); `/page` NAMES in [net.cpp](firmware/src/core/net.cpp) (index must match the enum). The SPL page commit `4b71ab4` is the template. |
| Background fetch task | `weatherTask` pattern in [Weather.cpp](firmware/src/boards/touch349/gadget/Weather.cpp): mutex, core 0, refetch on `settings::version()` change, `Weather_Get()` copy. |
| HTTPS from the board | `check()` in [UpdateCheck.cpp](firmware/src/core/UpdateCheck.cpp): TLS handshake needs the mbedTLS allocator pointed at PSRAM for the duration of the request (`mbedtls_platform_set_calloc_free`), and a `MIN_FREE_HEAP` guard. Move that into a small shared helper (`core/Https.h`) used by both. |
| Settings storage + web page | [Settings.cpp](firmware/src/boards/touch349/gadget/Settings.cpp) (`Values`, `serialize`, `parse`), [Settings.h](firmware/src/boards/touch349/gadget/Settings.h), [SettingsPage.cpp](firmware/src/boards/touch349/gadget/SettingsPage.cpp) (embedded HTML/JS). On-device Pages toggle ([SettingsUi.cpp](firmware/src/boards/touch349/gadget/SettingsUi.cpp)) iterates `Gadget_Page*`, so it picks the new page up automatically. |
| Drawing | `vfd::rect/frame/text/seg/clip` ([Vfd.h](firmware/src/boards/touch349/gadget/Vfd.h)), per-theme split like [WeatherFaces.cpp](firmware/src/boards/touch349/gadget/WeatherFaces.cpp) (`MachineDigits_Draw`, `theme::current()`, `L()` for en/tr text). |
| Host tests | [firmware/test/spl_dsp_test.cpp](firmware/test/spl_dsp_test.cpp) pattern: pure logic in a header, compiled on the host. |

## WeatherFlow API (swd.weatherflow.com, HTTPS)

Auth: personal access token from tempestwx.com > Settings > Data Authorizations. Send it as
`Authorization: Bearer <token>` (keeps it out of URLs and logs). All calls verified against a **live response first**
(step 1 below) because field names/units are from the public docs.

| Call | Used for | Poll |
|---|---|---|
| `GET /swd/rest/stations` | one-time lookup: station id, name, and the `ST` device id | on demand |
| `GET /swd/rest/observations/station/{station_id}` | `obs[0]`: `air_temperature`, `relative_humidity`, `wind_avg`, `wind_gust`, `wind_direction`, `sea_level_pressure`, `pressure_trend`, `feels_like`, `dew_point`, `precip_accum_local_day`, `precip_accum_last_1hr`, `precip_accum_local_yesterday`. Metric (m/s, mm, hPa, °C), converted on the device. | 60 s |
| `GET /swd/rest/better_forecast?station_id={id}` | next 24 hourly `air_temperature` + `precip_probability`, today's high/low | 30 min |
| `GET /swd/rest/observations/device/{device_id}?time_start=..&time_end=..` | last 24 h of 1-minute obs, `obs[i][7]` = air temp, for backfilling the graph | once after boot / station change |

Responses can be large (hourly forecast for 10 days, 1440 history rows), and the project parses JSON by string search
(no ArduinoJson). So the large calls are **stream-parsed**: read the `WiFiClient` in chunks, run a small incremental
scanner, keep only the needed values, and close the connection early. Use `setCACertBundle` if it fits, else
`setInsecure()` as `UpdateCheck` does; either way the token only goes to swd.weatherflow.com and is never logged.

## Settings and credentials

New keys in the settings file / `/api/settings` text (parsed in `Settings.cpp`, accessors in `Settings.h`):

```
tempest_token=...       personal access token
tempest_station=12345   station id
tempest_device=67890    ST device id (for history), filled by the lookup
tempest_name=Back yard  shown on the settings page
```

Security: `GET /api/settings` is unauthenticated on the LAN, so it must not return the token. `serialize()` gets a
`for_file` flag; the HTTP text emits `tempest_token=` blank plus `tempest_token_set=1`. On POST a blank token keeps the
stored one, `-` clears it. (The JS `serialize()` in SettingsPage.cpp must round-trip the new keys.)

Settings page (phone) gets a **Tempest station** section:
1. Token field (password input, shows "saved" state); Save.
2. **Find my stations** button → `POST /cmd name=tempest arg=stations`; the device calls `/stations` with the saved
   token and answers JSON `[{id,name,device_id}]` (device-side lookup avoids any browser CORS dependency).
3. Pick from a dropdown, or type the station id by hand; Save. Shows last status ("OK, 42 s ago" / "HTTP 401: check
   token") from `POST /cmd name=tempest arg=status`.
4. A `['tempest','Tempest','Tempest']` row in the JS `PAGES` list for the enable/disable checkbox.

## Page registration

- `Mode::Tempest` appended **at the end** of the enum in `state.h` and `"tempest"` appended to NAMES in `net.cpp`
  `/page` (index-aligned), plus `PAGES[]` entry `{Mode::Tempest,"tempest","TEMPEST","TEMPEST",true}` placed after
  weather.
- `pageInRing()`: in the ring only when enabled (not in `hide=`) **and configured** (token + station set), so
  updating never adds a dead page. Opened directly via `/page name=tempest` while unconfigured, it shows "SET UP AT
  <name>.local/settings".
- `Gadget_Draws`, `Gadget_Render`, `frameMsBase` (1000 ms; 250 ms while a tap overlay is up), hint table entry,
  `Tempest_Begin()` next to `Weather_Begin()`, `/cmd name=tempest` dispatch in `Gadget_Command`.
- Tap cycles the watermark span (12 h → 24 h → off) and shows it in a banner.

## Data module: `Tempest.h/.cpp` (+ `TempestParse.h`)

```
struct TempestNow { bool valid; uint32_t obs_epoch, fetched_ms;
  float temp, feels, dew, humidity, wind, gust, press; int wind_dir; int8_t press_trend;
  float rain_day, rain_hour, rain_yday; float hi, lo; }
struct TempestTrend { int16_t past[49], fut[49]; /* tenths, 30 min step, INT16_MIN = no data */ int npast, nfut; }
Tempest_Begin(); TempestNow Tempest_Get(); TempestTrend Tempest_Trend(); String Tempest_Command(arg);
```

- Task on core 0 (own stack ≥ 10 KB for TLS), waits for Wi-Fi + SNTP, skips a cycle when free heap < guard, backs off
  (60 s → 5 min) on failure, restarts at once when `settings::version()` changes.
- Trend ring: after boot/station change, backfill 24 h at 30-min buckets from the device obs; thereafter the 60 s
  observation updates the newest bucket. Forecast half from the hourly array (interpolated to 30 min).
- Units follow the existing `unit=c|f` setting: °C/km/h/hPa/mm or °F/mph/inHg/in. Conversions live in
  `TempestParse.h` (pure, tested on the host).
- `TempestParse.h`: the incremental scanners (find `"key":` then read a number/string across chunk boundaries), unit
  conversion, bucketing, auto-scale of the graph range.

## Layout (640x172, `TempestFace.cpp`)

```
 ┌──────────────────────────────────────────────────────────────────────────────┐
 │ ░░ trend watermark: filled area + line, faint, full width; "now" tick  ░░░░░ │
 │  23°        HUM 62%        ╭───N───╮        RAIN                              │
 │  (big 7-seg) DEW 15°       │ W  14  E│  ◄ arrow marks wind-from  TODAY 2.4 mm  │
 │  feels 25°   1013 hPa ▲    │  km/h S │        LAST HR 0.3   YEST 5.1           │
 │  H 26  L 14  ───────────   ╰──G 22──╯        CHANCE 40%                       │
 └──────────────────────────────────────────────────────────────────────────────┘
```

- **Watermark**: 49 columns × ~13 px wide, area under the curve filled with the dim/ghost ink, curve edge one step
  brighter, past solid and forecast hatched (every other pixel row), a 1-px "now" divider at the join, 3 faint
  labelled gridlines (min/max °). Auto-scaled to the data with padding. Drawn first, text on top. Precomputed per
  data update into a column-height array so a frame is just rect fills.
- **Left block (x 20-230)**: big temperature digits (same 56x92 cell as the Open-Meteo page: `seg()` in VFD,
  `MachineDigits_Draw` in the machine looks) with the degree ring; under it feels-like and today's high/low.
- **Middle (x 235-340)**: humidity, dew point, pressure with a trend arrow (rising/falling/steady).
- **Compass (centre x≈430, r≈58)**: ring of 16 ticks (N/E/S/W longer, "N" lit), a bright marker + short tail at the
  bearing the wind blows *from*, speed in the centre in large digits with the unit below, gust underneath the ring.
  Built from `rect` dots on a precomputed sin/cos table: no new primitives. Calm (< 1) hides the marker.
- **Rain (x 520-630)**: today in the largest type, last hour and yesterday below, forecast chance from the hourly
  data; a mini 12-bar hourly precipitation strip optional if space allows. Rain-now state tints the block.
- **Themes**: `theme::current()` switch as in `WeatherFaces.cpp`: VFD (glow, ghost segments), C64 / Amiga / 2600 use
  the machine font, their palette and pixel grid (2 px Amiga, 4 px others). The watermark column width and compass
  tick size scale with the grid. Turkish/English labels via `L()`.
- Stale data (> 5 min old) dims the digits and shows `NO DATA` in the corner; 401/403 shows `CHECK TOKEN`.

## Implementation order

0. Branch + copy plan to `docs/`.
1. Throwaway `curl` with the real token (not committed): save sample JSON for `/stations`, observations,
   `better_forecast`, device obs into the scratchpad; confirm field names, units, array order and sizes. Adjust this
   plan where they differ.
2. `TempestParse.h` + host test (`firmware/test/tempest_parse_test.cpp`) against the saved samples, including chunk
   boundary splits and unit conversion.
3. Shared HTTPS helper, `Tempest.cpp` task + `/cmd tempest` (stations, status).
4. Settings keys, token masking, settings page section, page toggle.
5. `Mode::Tempest` wiring in Gadget/state/net.
6. `TempestFace.cpp`: VFD look first, then the three machine looks.
7. README: one paragraph + settings note (the README is the user-facing doc).

## Verification

- Host: compile and run the parse test (same command pattern as the SPL test) – scanner, bucketing, conversions.
- `./build.sh` compiles; check the app image stays under `APP_MAX` (4.5 MB).
- On the board (flash USB or `./build.sh phosphor-xxxx.local`):
  - `/settings`: enter token → Save → Find my stations → pick → Save; confirm `GET /api/settings` never shows the token.
  - Page appears in the ring only once configured; untick it → gone; on-device Settings > Pages shows it too.
  - `POST /page name=tempest` renders in all four looks (`/cmd theme` or Settings > Theme); compare numbers with the
    Tempest app; wind arrow vs. the app's direction; rain today/last hour; pressure trend.
  - Bad token → `CHECK TOKEN`; unplug Wi-Fi → stale dimming, recovery after reconnect.
  - Radio playing while the page polls: no audible stutter at the 60 s fetch; free heap in `/status` before/after (as
    UpdateCheck reports) shows no leak after an hour.
  - Fahrenheit setting switches all units; Turkish setting switches labels.
- Screenshots of the four looks for `docs/img/` if wanted for the README.

## Risks

- TLS memory/CPU while the radio streams (mitigated by PSRAM allocator, heap guard, 60 s cadence, stream parsing; fall
  back to 2 min cadence while the radio plays if stutter is audible).
- API field/units differences from the docs (step 1 catches this).
- Token on the LAN (masked on GET; stored in plain text in LittleFS like the Wi-Fi/OTA secrets already are).
- Layout crowding at 172 px height; the watermark must stay quiet enough not to hurt legibility, so contrast is tuned
  per theme on the real panel.
