# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

Phosphor is Arduino-framework firmware for one board, the Waveshare ESP32-S3-Touch-LCD-3.49 (640x172 touch bar): a desk gadget with a clock, weather, internet radio, timers, pixel scenes, games and tools, each drawn in four looks (VFD, C64, Amiga, Atari 2600).

This checkout's `origin` is a fork (`KD4Z/phosphor`). README badges, the installer page, the attestation command and the on-device update check all point at upstream `melihkoray/phosphor`.

## Commands

```bash
./build.sh                       # compile; outputs in build/ (app, phosphor-full.bin, assets.bin)
./build.sh /dev/cu.usbmodemXXX   # compile and flash over USB
./build.sh desk.local            # compile and OTA; needs OTA_TOKEN in firmware/secrets.h, already flashed once
```

- Needs `arduino-cli` with `esp32:esp32@3.3.12` (the version CI pins) and `python3`. `build.sh` installs the pinned U8g2, WiFiManager and SensorLib versions; ESP32-audioI2S and QRCode are vendored in `libraries/`.
- On Windows run `build.sh` from Git Bash. It treats only `/dev/*` arguments as serial ports, so `COM5` would be taken for an OTA hostname. Build without an argument, then `arduino-cli upload --fqbn <FQBN from build.sh> --port COM5 --input-dir build firmware` and `esptool --chip esp32s3 --port COM5 write_flash 0x910000 build/assets.bin`.
- There is no linter. The only automated test is a host test of the runner game's rules (needs a host `g++`); CI does not run it:

```bash
g++ -std=c++11 -O2 -Wall -o /tmp/runner_fair_test firmware/test/runner_fair_test.cpp && /tmp/runner_fair_test
# -v lists failing seeds, -d <seed> [jitter] traces one run, -j <seconds> stress-tests timing
```

Run it after any change to `RunnerSim.h`, which must stay free of Arduino and drawing code so the test runs the same rules as the device.

A running board can be checked over HTTP: `GET /status`, `GET /screen` (raw RGB565 640x172), `POST /page name=...`, `POST /cmd name=... arg=...` (see the README's HTTP API table and the header comment of `core/net.cpp`).

## Architecture

**Layers** (under `firmware/`):
- `firmware.ino`: setup/loop. Redraws when `state.dirty`, or at `board().frameIntervalMs()`.
- `src/core/`: board-independent Wi-Fi portal, HTTP API, OTA, Improv Serial, audio queue, asset pack, update check. It reaches hardware only through the `Board` interface (`core/Board.h`) and shares the global `DeviceState state` (`core/state.h`).
- `src/boards/touch349/`: the single `Board` subclass. Panel, touch gestures, buttons, backlight, power. It detects V1 vs V2 hardware at boot (`detectRevision`).
- `src/boards/touch349/gadget/`: nearly all user-visible behaviour. `Gadget.cpp` owns the swipe ring of pages and dispatches `Gadget_Tick` / `Gadget_Render` / `Gadget_Gesture` to per-page files. Tools and games are `App` structs (`Apps.h`) listed in `TOOLS` or `PLAY` in `Apps.cpp`.
- `src/hw/`: I2C, RTC and ADC helpers.

The legacy U8g2 pages in `Touch349Ui.cpp` and the KEY/invert handling in `firmware.ino` are only for what the gadget does not draw (message, info, pushed image).

**Drawing.** Everything ends up in one 640x172 RGB565 canvas, which the board rotates into the portrait panel.
- `Vfd.h`: the drawing kit (text, 7-segment digits, sprites) for all looks, not only VFD.
- `Theme.h`: swaps palette, font, effects and scene color mode; `theme::decorate()` adds the look's border after each page.
- `Px.h`: 320x86 palette-indexed layer for pixel scenes, recolored per theme at `present()`.
- `RetroScene.h`: for C64/Amiga/Atari, draws a prepared picture from the asset pack with code-drawn effects on top. It returns false without a picture or pack, and the caller must then draw the plain scene. `RetroArtTable.h` holds per-picture effect coordinates.
- Pages often branch on `theme::current() != theme::VFD` into separate layouts (`ClockFaces`, `RadioFace`, `WeatherFaces`, `TimerFaces`), so check a visual change in all four looks.

**Adding or renaming a page** touches several hand-synced lists:
- `Mode` enum in `core/state.h`. Append rather than reorder: first-visit hint bits in NVS are indexed by its value.
- Two copies of the mode names in `core/net.cpp` (`sendStatus` and the `/page` handler), in enum order.
- In `Gadget.cpp`: `PAGES`, `HINTS`, `Gadget_Draws`, `Gadget_Render`, `frameMsBase`, and `ambient()` if auto page turn should include it.
- The JavaScript `PAGES` array in `SettingsPage.cpp`, and the help pages in `SettingsUi.cpp`.

**Settings** are a `key=value` text file on the `ffat` partition (format documented in `Settings.h`), edited both by the web page (`SettingsPage.cpp`) and on the device (`SettingsUi.cpp`). Alarm, volume, theme, Wi-Fi name and similar state live in NVS. Every on-screen string is English and Turkish, via `L("EN", "TR")`.

**Flash and assets.** `firmware/partitions.csv` overrides the FQBN's partition scheme: two 4.5 MB app slots plus a read-only `assets` partition. `tools/pack_assets.py` packs `assets/` into it (entry name = file stem, unique, at most 23 bytes). Partition offsets are repeated in `build.sh` and `docs/manifest.json`, and the partition size in `pack_assets.py`.

**Runtime constraints.** A task watchdog reboots the board if `loop()` stalls for 40 s (`core/Watchdog.h`), so long handlers must feed it. Audio init, playback and radio run in their own tasks. Internal RAM is scarce; large buffers go in PSRAM.

## Generated files

Edit the source, not the output:

| Output | Generator |
|---|---|
| `gadget/GameFenerArt.h/.cpp`, `design/fener-lcd/*.png` | `python3 tools/fener_lcd.py` (NumPy, Pillow) |
| `gadget/ThemeFonts.h` | `design/themes/export_fonts.py`, from `design/themes/fonts.json` |
| `design/themes/fonts.json`, mockups and PNGs | `node design/themes/build.mjs` |
| `assets/art/*.img` | `design/retro-proto/build_art.sh` (zsh), driven by `art.txt` and `convert.py` |

Some source comments cite `DESIGN.md` and `design/retro/`, which are not in the repository.

## CI and releases

`.github/workflows/build.yml` builds every push and PR. A push to `main` also deploys `docs/` with the binaries to GitHub Pages (the web installer); a `v*` tag creates a release. If nothing under `firmware`, `libraries`, `assets`, `tools/pack_assets.py` or `build.sh` changed since the last tag, the build keeps that tag as its version, because the update check only works with plain `x.y.z` versions.

## Commit
Do not include Co-Authored-By attribution in commit comments
