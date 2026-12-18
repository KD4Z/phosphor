#ifdef BOARD_TOUCH349

#include "TempestFace.h"
#include "ClockFaces.h"
#include "MachineDigits.h"
#include "Settings.h"
#include "Theme.h"
#include "ThemeFonts.h"
#include "Vfd.h"

using namespace vfd;
using px::rgb;
using namespace tempest;

namespace {

constexpr int STALE_MS = 5 * 60 * 1000;
constexpr int PLOT_X = 8, PLOT_W = 624, PLOT_Y = 6, PLOT_H = 160;  // the watermark's box

uint16_t mix(uint16_t a, uint16_t b, int pct)  // RGB565, b's share in %
{
  int r = (((a >> 11) & 31) * (100 - pct) + ((b >> 11) & 31) * pct) / 100;
  int g = (((a >> 5) & 63) * (100 - pct) + ((b >> 5) & 63) * pct) / 100;
  int bl = ((a & 31) * (100 - pct) + (b & 31) * pct) / 100;
  return (r << 11) | (g << 5) | bl;
}

// The machine looks draw their own font, flat; the VFD look keeps its dots and glow.
Style lookStyle()
{
  switch (theme::current()) {
    case theme::C64: return { &C64_FONT, false, false, false };
    case theme::AMIGA: return { &AMIGA_FONT, false, false, false };
    case theme::ATARI: return { &VFD_FONT, false, false, false };
    default: return style();
  }
}

// ---- numbers in the unit of the settings ----

String num(float v, int decimals)
{
  char b[16];
  snprintf(b, sizeof(b), "%.*f", decimals, v);
  if (!strcmp(b, "-0") || !strcmp(b, "-0.0")) strcpy(b, decimals ? "0.0" : "0");
  return b;
}
float tempOf(float c) { return settings::fahrenheit() ? cToF(c) : c; }
String percent(int v) { return settings::tr() ? "%" + String(v) : String(v) + "%"; }

// ---- watermark ----

struct Plot {
  int cols = 0;
  int16_t v[TREND_N];  // visible values, left to right
  int now_col = 0;
  int lo = 0, hi = 0;
};

bool plotOf(const TempestTrend &t, int span, Plot &p)
{
  int half = span == 0 ? 12 : 24;
  p.cols = 2 * half + 1;
  p.now_col = half;
  for (int i = 0; i < TREND_N; i++) p.v[i] = NO_DATA;  // scale() reads all of them; the 12 h view fills only 25
  for (int i = -half; i <= half; i++) p.v[i + half] = i <= 0 ? t.past[TREND_N - 1 + i] : t.fut[i];
  return scale(p.v, p.v, p.lo, p.hi);
}

void watermark(const Plot &p)
{
  bool vfd = theme::current() == theme::VFD;
  uint16_t fill = vfd ? GHOST : mix(BG, HALO, 22), edge = vfd ? HALO : mix(BG, HALO, 50);
  clip(PLOT_X, PLOT_Y, PLOT_X + PLOT_W, PLOT_Y + PLOT_H);
  // dotted lines at the range's ends, labelled with their values
  for (int k = 0; k < 2; k++) {
    int y = PLOT_Y + PLOT_H - 1 - height(k ? p.hi : p.lo, p.lo, p.hi, PLOT_H - 2);
    for (int x = PLOT_X; x < PLOT_X + PLOT_W; x += 8) rect(x, y, 3, 1, edge);
  }
  for (int i = 0; i < p.cols; i++) {
    if (p.v[i] == NO_DATA) continue;
    int x0 = PLOT_X + i * PLOT_W / p.cols, x1 = PLOT_X + (i + 1) * PLOT_W / p.cols, w = x1 - x0;
    int h = height(p.v[i], p.lo, p.hi, PLOT_H - 2) + 1, top = PLOT_Y + PLOT_H - h;
    if (i <= p.now_col) {
      rect(x0, top, w, h, fill);
    } else {  // the forecast is hatched: every other pixel row
      for (int y = top + 2; y < PLOT_Y + PLOT_H; y += 2) rect(x0, y, w, 1, fill);
    }
    rect(x0, top, w, 2, edge);
  }
  int xn = PLOT_X + p.now_col * PLOT_W / p.cols + PLOT_W / p.cols / 2;
  rect(xn, PLOT_Y, 1, PLOT_H, edge);
  noClip();
}

// ---- pieces ----

void ringAt(int x, int y, bool vfd, bool hot)  // the degree ring after the big temperature
{
  Ink ink = hot ? HOT_INK : LIT_INK;
  if (vfd) {
    rect(x, y, 18, 18, ink.h);
    rect(x + 2, y + 2, 14, 14, ink.c);
    rect(x + 6, y + 6, 6, 6, BG);
  } else {
    rect(x, y, 18, 18, ink.c);
    rect(x + 4, y + 4, 10, 10, BG);
  }
}

void arrow(int x, int y, int dir, uint16_t color, int s = 3)  // trend: 1 up, -1 down, 0 nothing; 5s wide, 6s tall
{
  if (dir == 0) return;
  int head = dir > 0 ? y : y + 3 * s, stem = dir > 0 ? y + 3 * s : y;
  for (int r = 0; r < 3; r++) rect(x + (dir > 0 ? 2 - r : r) * s, head + r * s, (dir > 0 ? 2 * r + 1 : 5 - 2 * r) * s, s, color);
  rect(x + 2 * s, stem, s, 3 * s, color);
}

void compass(int cx, int cy, const TempestNow &n, bool live, bool vfd)
{
  const int R = 56;
  bool amiga = theme::current() == theme::AMIGA;
  int d = vfd ? 3 : amiga ? 2 : 4;  // dot of the ring: the machine's pixel
  static const float S[16] = { 0, .3827f, .7071f, .9239f, 1, .9239f, .7071f, .3827f, 0, -.3827f, -.7071f, -.9239f, -1, -.9239f, -.7071f, -.3827f };
  auto sinT = [&](int k) { return S[k & 15]; };
  auto cosT = [&](int k) { return S[(k + 4) & 15]; };
  for (int k = 0; k < 16; k++) {
    bool card = (k & 3) == 0;
    uint16_t color = k == 0 ? HOT : card ? LIT : DIM;
    for (int j = 0; j < (card ? 2 : 1); j++) {
      int r = R - j * (d + 2);
      int s = card ? d * 2 : d;
      rect(cx + (int)lroundf(sinT(k) * r) - s / 2, cy - (int)lroundf(cosT(k) * r) - s / 2, s, s, color);
    }
  }
  if (live && n.wind > 0.5f) {  // the bearing the wind blows from: a bright block on the ring, a tail toward the middle
    float a = n.wind_dir * 3.14159265f / 180.0f, sx = sinf(a), cy_ = -cosf(a);
    for (int j = 3; j >= 0; j--) {
      int r = R - 2 - j * (d + 3), s = j == 0 ? d * 4 : d * 2 - j + 1;
      int x = cx + (int)lroundf(sx * r) - s / 2, y = cy + (int)lroundf(cy_ * r) - s / 2;
      if (vfd && j == 0) rect(x - 2, y - 2, s + 4, s + 4, HOTH);
      rect(x, y, s, s, j == 0 ? HOT : LIT);
    }
  }
}

}  // namespace

void TempestFace_Setup(const char *address)
{
  Style saved = style();
  setStyle(lookStyle());
  clear();
  text("TEMPEST", 20, 24, 4, LIT_INK);
  text(L("SET UP AT", "KURULUM:"), 20, 80, 2, DIM_INK);
  text(address, 20, 108, 2, LIT_INK);
  setStyle(saved);
}

void TempestFace_Draw(const TempestNow &n, const TempestTrend &trend, int span, const String &station)
{
  Style saved = style();
  setStyle(lookStyle());
  bool vfd = theme::current() == theme::VFD, atari = theme::current() == theme::ATARI;
  clear();

  bool fresh = n.valid && n.code == 200 && millis() - n.fetched_ms < STALE_MS;
  bool have = n.valid;
  const Ink &main = fresh ? LIT_INK : DIM_INK;

  if (span < 2) {
    Plot p;
    if (plotOf(trend, span, p)) {
      watermark(p);
      char b[12];
      snprintf(b, sizeof(b), "%d", (int)lroundf(tempOf(p.hi / 10.0f)));
      text(b, 4, 4, 2, DIM_INK);
      snprintf(b, sizeof(b), "%d", (int)lroundf(tempOf(p.lo / 10.0f)));
      text(b, 4, 157, 2, DIM_INK);
    }
  }

  // ---- temperature (left) ----
  // nn.n below 100, whole degrees from 100 up. The point is drawn here: neither digit font has one.
  float tv = have ? tempOf(n.temp) : 0;
  bool tenths = have && fabsf(tv) < 99.95f;
  char buf[12], frac[2] = "";
  if (tenths) {
    snprintf(buf, sizeof(buf), "%.1f", tv);
    char *dot = strchr(buf, '.');
    frac[0] = dot[1], frac[1] = 0, *dot = 0;
    if (!strcmp(buf, "-0")) strcpy(buf, "0");  // -0.04 rounds to "-0.0"
  } else if (have) snprintf(buf, sizeof(buf), "%d", (int)lroundf(tv));
  else strcpy(buf, "--");
  int nd = strlen(buf) + (tenths ? 1 : 0);  // characters drawn
  bool wide = nd >= 3;
  int cell = nd >= 4 ? 32 : wide ? 40 : 56, gap = nd >= 4 ? 6 : wide ? 8 : 10, thick = cell >= 56 ? 10 : 8, end;
  if (!tenths && strlen(buf) < 2) memmove(buf + 1, buf, strlen(buf) + 1), buf[0] = ' ';
  auto digits = [&](const char *t, int x) {
    if (vfd) return seg(t, x, 22, cell, 92, thick, gap, { fresh ? LIT : DIM, fresh ? HALO : NONE, GHOST });
    MachineDigits_Draw(t, x, 22, cell, 92, gap);
    return x + (int)strlen(t) * (cell + gap);
  };
  end = digits(buf, 20);
  if (tenths) {
    int dx = end - gap + 7, ds = 8;
    if (vfd) rect(dx - 2, 22 + 92 - ds - 2, ds + 4, ds + 4, main.h);
    rect(dx, 22 + 92 - ds, ds, ds, main.c);
    end = digits(frac, dx + ds + 7);
  }
  if (have) {
    ringAt(end - gap + 8, 20, vfd, false);
    arrow(end - gap + 7, 48, n.temp_trend, HOT, 4);  // under the ring: warmer / colder than the last reading
  }

  if (have) {
    text((String(L("FEELS ", "HİS ")) + num(tempOf(n.feels), 0)).c_str(), 20, 122, 2, main);
    if (n.has_day) text((String("H ") + num(tempOf(n.hi), 0) + "  L " + num(tempOf(n.lo), 0)).c_str(), 56, 140, 2, DIM_INK);
  }

  // ---- humidity, dew point, pressure (middle) ----
  if (have) {
    const int mx = 224, vx = mx + 16;  // labels at mx, values left-aligned at vx; the pressure arrow sits in the gap
    bool f = settings::fahrenheit();
    text(L("HUM", "NEM"), mx, 18, 2, DIM_INK);
    text(percent((int)lroundf(n.humidity)).c_str(), vx, 36, 2, main);
    text(L("DEW", "ÇİĞ"), mx, 66, 2, DIM_INK);
    text(num(tempOf(n.dew), 0).c_str(), vx, 84, 2, main);
    text(f ? "INHG" : "HPA", mx, 114, 2, DIM_INK);
    String pr = f ? num(hpaToInHg(n.press), 2) : num(n.press, 0);
    arrow(mx, 132, n.press_trend, HOT, 2);  // left of the digits
    text(pr.c_str(), vx, 132, 2, main);
  }

  // ---- wind: compass (centre) ----
  const int cx = 440, cy = 90;
  compass(cx, cy, n, fresh, vfd);
  text("N", cx - (textWidth("N", 2) / 2), cy - 56 - 24, 2, { HOT, HOTH });
  if (have) {
    bool f = settings::fahrenheit();
    float w = f ? mpsToMph(n.wind) : mpsToKmh(n.wind), g = f ? mpsToMph(n.gust) : mpsToKmh(n.gust);
    char ws[8];
    snprintf(ws, sizeof(ws), "%d", (int)lroundf(w));
    int len = strlen(ws), cw = len > 2 ? 18 : 24, gp = 4, total = len * (cw + gp) - gp;
    int sx = cx - total / 2;
    if (vfd) seg(ws, sx, cy - 28, cw, 40, 5, gp, { fresh ? LIT : DIM, fresh ? HALO : NONE, GHOST });
    else MachineDigits_Draw(ws, sx, cy - 28, cw, 40, gp);
    const char *unit = f ? "MPH" : L("KM/H", "KM/SA");
    text(unit, cx - textWidth(unit, 2) / 2, cy + 20, 2, DIM_INK);
    String gs = String(L("GUST ", "HIZ ")) + num(g, 0) + "  " + compass16(n.wind_dir);
    text(gs.c_str(), cx - textWidth(gs.c_str(), 2) / 2, cy + 56 + 6, 2, main);
  }

  // ---- rain (right) ----
  if (have) {
    const int rx = 516;
    bool f = settings::fahrenheit();
    auto mm = [&](float v) { return f ? num(mmToIn(v), 2) : num(v, 1); };
    text(L("TODAY", "BUGÜN"), rx, 18, 2, DIM_INK);
    String today = mm(n.rain_day);
    int ux = text(today.c_str(), rx, 36, 3, n.rain_hour > 0 ? HOT_INK : main) + 8;
    const char *ru = f ? "IN" : "MM";
    if (ux + textWidth(ru, 2) <= W - 8) text(ru, ux, 36 + 8, 2, DIM_INK);  // on the digits' line, bottoms level
    else text(ru, rx, 66, 2, DIM_INK);  // the wide machine fonts leave no room: under them
    // A line "LABEL value"; the wide machine fonts shorten the label when it would run off the screen.
    auto line = [&](const char *label, const char *shortLabel, const String &v, int y) {
      String full = String(label) + " " + v;
      text((rx + textWidth(full.c_str(), 2) <= W - 6 ? full : String(shortLabel) + " " + v).c_str(), rx, y, 2, main);
    };
    line("1H", "1H", mm(n.rain_hour), 86);
    line(L("YEST", "DÜN"), L("YST", "DN"), mm(n.rain_yday), 104);
    if (n.has_year) line("YTD", "YTD", f ? num(mmToIn(n.rain_year), 1) : num(n.rain_year, 0), 122);
    if (n.rain_chance >= 0) line(L("CH", "İH"), L("CH", "İH"), percent(n.rain_chance), 140);
  }

  // ---- state ----
  const char *msg = nullptr;
  if (n.code == 401 || n.code == 403) msg = L("CHECK TOKEN", "TOKEN'I KONTROL ET");
  else if (!have) msg = n.code ? L("NO DATA", "VERİ YOK") : L("WAIT", "BEKLE");
  else if (!fresh) msg = L("NO DATA", "VERİ YOK");
  if (msg) text(msg, W - 10 - textWidth(msg, 2), 2, 2, HOT_INK);
  else if (station.length() && !atari && span == 2) text(station.c_str(), W - 10 - textWidth(station.c_str(), 2), 2, 2, DIM_INK);
  setStyle(saved);
}

#endif
