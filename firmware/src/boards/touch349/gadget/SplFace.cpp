#ifdef BOARD_TOUCH349

#include "SplFace.h"
#include <Preferences.h>
#include <math.h>
#include "../../../core/state.h"
#include "Mic.h"
#include "Radio.h"
#include "Settings.h"
#include "Theme.h"
#include "Vfd.h"

using namespace vfd;

// Layout: digits left, spectrum right, buttons under the digits (the radio page's preset row).
static constexpr int DIG_X = 16, DIG_Y = 14, DIG_W = 64, DIG_H = 96, DIG_T = 12, DIG_GAP = 10;
static constexpr int LINE_Y = 118;
static constexpr int BTN_Y = 136, BTN_H = 28;
static constexpr int SPEC_X = 262, SPEC_PITCH = 19, SPEC_ROWS = 14, SPEC_BOT = 131;  // row 0 sits at y = SPEC_BOT
static constexpr int SPEC_W = SPEC_PITCH * spl::BANDS;
// Calibration controls sit centred in the analyzer area: three keys 90 wide, 12 apart
static constexpr int CAL_CX = SPEC_X - 4 + SPEC_W / 2, CAL_KEY_W = 90, CAL_KEY_GAP = 12;
static constexpr int CAL_X0 = CAL_CX - (3 * CAL_KEY_W + 2 * CAL_KEY_GAP) / 2;
static constexpr float SPEC_FLOOR_DB = 30, SPEC_STEP_DB = 5;
static constexpr float DEFAULT_OFFSET = 111.8;  // until calibrated: dB SPL = dB re full scale + offset

static Preferences prefs;
static bool loaded = false;
static float offsets[2] = {DEFAULT_OFFSET, DEFAULT_OFFSET};  // [0] A weighting, [1] C weighting
#define offset_db offsets[Mic_WeightingA() ? 0 : 1]  // the one for the weighting in use
static bool cal_mode = false;
static bool radio_paused = false;
static uint8_t level[spl::BANDS], peak[spl::BANDS], hold[spl::BANDS];
static int shown = -1;  // the number on the digits, updated four times a second
static uint32_t shown_ms = 0;

static void save()
{
  prefs.begin("spl", false);
  prefs.putFloat("offa", offsets[0]);
  prefs.putFloat("offc", offsets[1]);
  prefs.putBool("a", Mic_WeightingA());
  prefs.end();
}

void SplFace_Begin()
{
  prefs.begin("spl", true);
  float old = prefs.getFloat("off", DEFAULT_OFFSET);  // before A and C were separate
  offsets[0] = prefs.getFloat("offa", old);
  offsets[1] = prefs.getFloat("offc", old);
  Mic_SetWeighting(prefs.getBool("a", true));
  prefs.end();
  loaded = true;
}

static float spl_db() { return Mic_LevelDb() + offset_db; }

// ---------------------------------------------------------------------------------------------------------------------
// Measuring
// ---------------------------------------------------------------------------------------------------------------------

static void startMeasuring()
{
  if (!Mic_Ready() || Mic_Running()) return;
  if (Radio_On()) {  // the speaker would be what it hears
    radio_paused = true;
    Radio_Stop();
  }
  Mic_Start();
  shown = -1;
  memset(level, 0, sizeof(level));
  memset(peak, 0, sizeof(peak));
}

static void stopMeasuring()
{
  Mic_Stop();
  cal_mode = false;
  shown = -1;
}

void SplFace_Tick()
{
  if (state.mode == Mode::Spl) return;
  if (Mic_Running() || cal_mode) stopMeasuring();
  if (radio_paused) {
    radio_paused = false;
    Radio_Play(Radio_Station());
  }
}

uint32_t SplFace_FrameMs() { return Mic_Running() ? 50 : 500; }

// ---------------------------------------------------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------------------------------------------------

static int rowsFor(float band_db)
{
  float v = (band_db + offset_db - SPEC_FLOOR_DB) / SPEC_STEP_DB + 1;
  return constrain((int)floorf(v), 0, SPEC_ROWS);
}

static void spectrumStep()
{
  bool on = Mic_Running() && Mic_Blocks() > 0;
  for (int i = 0; i < spl::BANDS; i++) {
    uint8_t n = on ? rowsFor(Mic_BandDb(i)) : 0;
    level[i] = n >= level[i] ? n : level[i] - 1;
    if (level[i] >= peak[i]) {
      peak[i] = level[i];
      hold[i] = 12;
    } else if (hold[i]) {
      hold[i]--;
    } else if (peak[i]) {
      peak[i]--;
      hold[i] = 2;
    }
  }
}

// Peak-hold look of the radio page's equalizer: the level as one lit cell, the held peak as a thin cell above it.
// Dotted rule every 10 dB through the middle of that row's cells (rows are 5 dB: 30 dB is the bottom row; 100 dB closes the
// grid above the top row), and a small number on every other one. Drawn first, so the bars cover it.
static void grid()
{
  for (int d = 30; d <= 100; d += 10) {
    int y = SPEC_BOT - (d - (int)SPEC_FLOOR_DB) / (int)SPEC_STEP_DB * 9 + 3;
    for (int x = SPEC_X - 2; x < SPEC_X + SPEC_W - 4; x += 4) rect(x, y, 2, 1, GHOST);
    if (d % 20 == 0) {  // left aligned; "100" runs a little into the grid, and stays under the C64 border
      char n[4];
      snprintf(n, sizeof(n), "%d", d);
      text(n, SPEC_X - 28, max(y - 6, 7), 2, DIM_INK);
    }
  }
}

static void spectrum()
{
  spectrumStep();
  grid();
  for (int i = 0; i < spl::BANDS; i++) {
    int x = SPEC_X + i * SPEC_PITCH;
    rect(x + 7, SPEC_BOT - (SPEC_ROWS - 1) * 9, 1, (SPEC_ROWS - 1) * 9 + 6, GHOST);
    int l = level[i], pk = peak[i];
    if (l) {
      int y = SPEC_BOT - (l - 1) * 9;
      rect(x - 1, y - 1, 17, 8, HALO);
      rect(x, y, 15, 6, l >= SPEC_ROWS - 2 ? HOT : LIT);
    }
    if (pk && pk > l) {
      int y = SPEC_BOT - (pk - 1) * 9 + 2;
      rect(x - 1, y - 1, 17, 4, HOTH);
      rect(x, y, 15, 2, HOT);
    }
  }
  static const struct { int band; const char *label; } MARKS[] = { { 0, "31" }, { 4, "125" }, { 8, "500" }, { 12, "2K" }, { 16, "8K" } };
  for (auto &m : MARKS) text(m.label, SPEC_X + m.band * SPEC_PITCH, 150, 2, DIM_INK);
}

static void button(int x, int w, const char *label, bool lit)
{
  frame(x, BTN_Y, w, BTN_H, lit ? DIM : GHOST);
  text(label, x + w / 2 - textWidth(label, 2) / 2, BTN_Y + 7, 2, lit ? LIT_INK : GHOST_INK);
}

void SplFace_Draw()
{
  if (!loaded) SplFace_Begin();
  clear();
  bool run = Mic_Running(), got = run && Mic_Blocks() > 0, a = Mic_WeightingA();
  uint32_t now = millis();
  if (got && (shown < 0 || now - shown_ms >= 250)) {
    shown = constrain((int)lroundf(spl_db()), 0, 999);
    shown_ms = now;
  }
  char buf[8];
  if (got && shown >= 0) snprintf(buf, sizeof(buf), "%3d", shown);
  else strlcpy(buf, "---", sizeof(buf));
  bool over = got && Mic_Clipping();
  seg(buf, DIG_X, DIG_Y, DIG_W, DIG_H, DIG_T, DIG_GAP, over ? Ink{ HOT, HOTH, GHOST } : Ink{ LIT, HALO, GHOST });
  text("SPL", DIG_X + 6, DIG_Y + 6, 2, DIM_INK);  // top left of the hundreds digit; a lit 1 only uses its right side

  char line[40];
  if (cal_mode) {
    line[0] = 0;
  } else if (got) {
    snprintf(line, sizeof(line), "10 SEC MAX %d%s", constrain((int)lroundf(Mic_MaxDb() + offset_db), 0, 999), over ? "" : a ? " DBA" : " DBC");
  } else {
    line[0] = 0;
  }
  if (line[0]) text(line, DIG_X, LINE_Y, 2, DIM_INK);
  if (over) text("OVER", DIG_X + textWidth(line, 2) + 12, LINE_Y, 2, HOT_INK);  // takes the place of the unit

  if (cal_mode) {
    // no spectrum while calibrating: the value and its keys take the analyzer's place
    memset(level, 0, sizeof(level));
    memset(peak, 0, sizeof(peak));
    memset(hold, 0, sizeof(hold));
    char t[24], v[12];
    snprintf(t, sizeof(t), "%s %s", L("CAL OFFSET", "AYAR"), a ? "DBA" : "DBC");
    snprintf(v, sizeof(v), "%.1f", offset_db);
    text(t, CAL_CX - textWidth(t, 2) / 2, 34, 2, DIM_INK);
    text(v, CAL_CX - textWidth(v, 5) / 2, 62, 5, LIT_INK);
    button(CAL_X0, CAL_KEY_W, "-0.5", true);
    button(CAL_X0 + CAL_KEY_W + CAL_KEY_GAP, CAL_KEY_W, "+0.5", true);
    button(CAL_X0 + 2 * (CAL_KEY_W + CAL_KEY_GAP), CAL_KEY_W, L("DONE", "TAMAM"), true);
    return;
  }
  button(16, 100, "DBA", a);
  button(124, 100, "DBC", !a);
  spectrum();
  if (!got) {  // the message sits over the analyzer, away from the weighting keys
    const char *msg = run ? L("LISTENING", "DİNLİYOR") : Mic_Ready() ? L("TAP TO START", "BAŞLAMAK İÇİN DOKUN") : L("NO MIC", "MİKROFON YOK");
    int p = textWidth(msg, 3) <= SPEC_W - 20 ? 3 : 2, w = textWidth(msg, p), h = 7 * p;
    int cx = SPEC_X - 4 + SPEC_W / 2, cy = (DIG_Y + SPEC_BOT + 6) / 2;
    rect(cx - w / 2 - 12, cy - h / 2 - 10, w + 24, h + 20, BG);
    frame(cx - w / 2 - 12, cy - h / 2 - 10, w + 24, h + 20, DIM);
    text(msg, cx - w / 2, cy - h / 2, p, LIT_INK);
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Touch
// ---------------------------------------------------------------------------------------------------------------------

static void setWeighting(bool a)
{
  if (Mic_WeightingA() == a) return;
  Mic_SetWeighting(a);
  shown = -1;
  save();
}

void SplFace_Tap(int x, int y)
{
  if (y >= BTN_Y - 4 && cal_mode) {
    if (x >= CAL_X0 && x < CAL_X0 + 3 * CAL_KEY_W + 2 * CAL_KEY_GAP) {
      int k = (x - CAL_X0) / (CAL_KEY_W + CAL_KEY_GAP);
      if (k == 0) offset_db -= 0.5f;
      else if (k == 1) offset_db += 0.5f;
      else {
        cal_mode = false;
        save();
      }
      shown = -1;
    }
    return;
  }
  if (y >= BTN_Y - 4 && x < 240) {
    setWeighting(x < 120);
    return;
  }
  if (cal_mode) return;
  if (Mic_Running()) stopMeasuring();
  else startMeasuring();
}

void SplFace_Hold(int x, int y)
{
  if (y >= BTN_Y - 4 || x >= SPEC_X - 8) return;
  if (cal_mode) {
    cal_mode = false;
    save();
    return;
  }
  startMeasuring();
  cal_mode = Mic_Running();
}

// ---------------------------------------------------------------------------------------------------------------------
// HTTP
// ---------------------------------------------------------------------------------------------------------------------

String SplFace_Command(const String &arg)
{
  if (!loaded) SplFace_Begin();
  if (arg == "start") startMeasuring();
  else if (arg == "stop") stopMeasuring();
  else if (arg == "a" || arg == "c") setWeighting(arg == "a");
  else if (arg.startsWith("cal")) {  // the reference meter reads this now (same weighting): offset = reading - what we measure
    if (!Mic_Running() || !Mic_Blocks()) return "{\"error\":\"start first\"}";
    offset_db = arg.substring(3).toFloat() - Mic_LevelDb();
    save();
  } else if (arg.startsWith("offset")) {
    offset_db = arg.substring(6).toFloat();
    save();
  } else if (arg.startsWith("gain")) Mic_SetGain(arg.substring(4).toInt());
  else if (arg.startsWith("ch")) Mic_SetChannel(arg.substring(2).toInt());
  else if (arg.length() && arg != "state") return "{\"error\":\"start|stop|a|c|cal<dB>|offset<dB>|gain<n>|ch<n>\"}";
  float raw[2];
  Mic_RawDb(raw);
  char b[400];
  snprintf(b, sizeof(b),
           "{\"ready\":%s,\"running\":%s,\"weighting\":\"%s\",\"spl\":%.1f,\"max\":%.1f,\"dbfs\":%.1f,\"offset\":%.1f,\"clip\":%s,"
           "\"gain\":%d,\"ch\":%d,\"raw\":[%.1f,%.1f],\"blocks\":%u,\"dsp_us\":%u,\"dsp_peak_us\":%u,\"dsp_load\":%.1f}",
           Mic_Ready() ? "true" : "false", Mic_Running() ? "true" : "false", Mic_WeightingA() ? "A" : "C", spl_db(),
           Mic_MaxDb() + offset_db, Mic_LevelDb(), offset_db, Mic_Clipping() ? "true" : "false", Mic_Gain(), Mic_Channel(), raw[0],
           raw[1], (unsigned)Mic_Blocks(), (unsigned)Mic_DspUs(), (unsigned)Mic_DspPeakUs(), Mic_DspUs() / 250.0f);
  return b;
}

#endif
