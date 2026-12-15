#ifdef BOARD_TOUCH349

#include "Move.h"
#include "Px.h"
#include "MachineDigits.h"
#include "RetroScene.h"
#include "Radio.h"
#include "Settings.h"
#include "Theme.h"
#include "Vfd.h"

static constexpr uint32_t SIT_MS = 25 * 60000UL, MOVE_MS = 5 * 60000UL;

static bool running = false, moving = false;
static uint32_t left_ms = SIT_MS, last_ms = 0;
static uint32_t frame_no = 0;

bool Move_Running() { return running; }
bool Move_Moving() { return moving; }
uint32_t Move_LeftS() { return (left_ms + 999) / 1000; }
void Move_Skip() { left_ms = min(left_ms, (uint32_t)3000); }

void Move_Start()
{
  if (running) return;
  running = true;
  last_ms = millis();
}

void Move_Tap()
{
  if (running) running = false;
  else Move_Start();
  Radio_Beep(running ? 1046 : 660, 40);
}

void Move_Reset(bool beep)
{
  running = moving = false;
  left_ms = SIT_MS;
  if (beep) Radio_Beep(523, 60);
}

MoveEvent Move_Tick()
{
  uint32_t now = millis(), dt = now - last_ms;
  last_ms = now;
  if (!running) return MoveEvent::None;
  if (dt < left_ms) {
    left_ms -= dt;
    return MoveEvent::None;
  }
  moving = !moving;
  left_ms = moving ? MOVE_MS : SIT_MS;
  if (moving) Radio_Beep(784, 140, 4, 110);
  else Radio_Beep(1046, 120, 2, 110);
  return moving ? MoveEvent::GetUp : MoveEvent::SitDown;
}

// ---------------------------------------------------------------------------------------------------------------------
// Scenes, in Px pixels (320 x 86): the left part above the line of text
// ---------------------------------------------------------------------------------------------------------------------

namespace {

constexpr int SCENE_W = 216;   // the panel starts here
// Canvas y of the line of text along the bottom: 24 px, so the dots over an Ü and under a Ş have room. The C64 theme's
// border covers the last 6 px.
int stripY() { return theme::current() == theme::C64 ? 142 : 148; }

// A line drawn with a w x w brush: the limbs.
void limb(float x0, float y0, float x1, float y1, int w, uint8_t c)
{
  int n = (int)max(fabsf(x1 - x0), fabsf(y1 - y0)) + 1;
  for (int i = 0; i <= n; i++)
    px::rect((int)lroundf(x0 + (x1 - x0) * i / n - w * 0.5f), (int)lroundf(y0 + (y1 - y0) * i / n - w * 0.5f), w, w, c);
}

// Someone walking, seen from the side: x = the middle, ground = the y under the shoes, p = where in the stride (2 pi =
// two steps), dir = 1 to the right, -1 to the left. fat widens the limbs for machines with big pixels.
void walker(float x, int ground, float p, int dir, int fat, uint8_t hair)
{
  using namespace px;
  constexpr float THIGH = 9, SHIN = 9, TORSO = 12;
  struct Leg {
    float kx, ky, ax, ay;  // knee and ankle from the hip
  } leg[2];
  float reach = 0;
  for (int i = 0; i < 2; i++) {
    float a = p + i * PI, hip = 0.55f * sinf(a);
    float knee = 0.12f + 0.85f * max(0.0f, cosf(a));  // bent while the leg swings forward
    leg[i].kx = sinf(hip) * THIGH, leg[i].ky = cosf(hip) * THIGH;
    leg[i].ax = leg[i].kx + sinf(hip - knee) * SHIN, leg[i].ay = leg[i].ky + cosf(hip - knee) * SHIN;
    reach = max(reach, leg[i].ay);
  }
  float hy = ground - 3 - reach, sy = hy - TORSO;  // hip and shoulder; the lower foot stands on the ground
  auto drawLeg = [&](const Leg &l, uint8_t c) {
    limb(x, hy, x + dir * l.kx, hy + l.ky, 4 + fat, c);
    limb(x + dir * l.kx, hy + l.ky, x + dir * l.ax, hy + l.ay, 3 + fat, c);
    int fx = (int)lroundf(x + dir * l.ax), fy = (int)lroundf(hy + l.ay);
    rect(dir > 0 ? fx - 2 : fx - 4 - fat / 2, fy + 1, 7 + fat / 2, 2 + fat / 2, N6);
  };
  auto drawArm = [&](float swing, uint8_t sleeve) {
    float ex = sinf(swing) * 6, ey = cosf(swing) * 6, hx = ex + sinf(swing + 0.7f) * 6, hy2 = ey + cosf(swing + 0.7f) * 6;
    limb(x, sy + 1, x + dir * ex, sy + 1 + ey, 3 + fat / 2, sleeve);
    limb(x + dir * ex, sy + 1 + ey, x + dir * hx, sy + 1 + hy2, 3 + fat / 2, sleeve);
    rect((int)lroundf(x + dir * hx) - 1, (int)lroundf(sy + hy2), 3 + fat / 2, 3 + fat / 2, S3);
  };
  drawArm(0.6f * sinf(p), F2);
  drawLeg(leg[1], U2);
  limb(x, sy + 1, x, hy, 7 + fat, O1);
  drawLeg(leg[0], U1);
  rect((int)x - 1, (int)sy - 4, 3 + fat, 4, S3);  // neck
  disc((int)(x + dir), (int)sy - 7, 4, S3);
  rect((int)(x + dir) - 4, (int)sy - 12, 9, 4, hair);  // hair: the top and the back of the head
  rect(dir > 0 ? (int)x - 4 : (int)x + 1, (int)sy - 11, 4, 6, hair);
  drawArm(-0.6f * sinf(p), O1);
}

// A dark line around what is in the box, so it reads on any background.
void outline(int x0, int y0, int x1, int y1)
{
  using namespace px;
  constexpr uint8_t MARK = NIGHT;
  for (int y = max(1, y0); y < min(H - 1, y1); y++)
    for (int x = max(1, x0); x < min(W - 1, x1); x++) {
      if (buf[y][x] != CLR) continue;
      auto in = [](uint8_t c) { return c != CLR && c != MARK; };
      if (in(buf[y][x - 1]) || in(buf[y][x + 1]) || in(buf[y - 1][x]) || in(buf[y + 1][x])) buf[y][x] = MARK;
    }
}

constexpr float STEP = 0.8f;                    // Px pixels a frame
constexpr float STRIDE = 2 * PI / 34.0f;        // radians a pixel: the shoes do not slide

void steam(int x, int y)
{
  for (int s = 0; s < 2; s++)
    for (int k = 0; k < 7; k++)
      px::set(x + s * 3 + (int)(sinf(frame_no * 0.08f + k * 0.5f + s * 2) * 1.6f), y - k - (int)(frame_no * 0.3f + s * 5) % 5, k < 4 ? px::N5 : px::N4);
}

// The VFD theme's office: a bright window, the desk with screen and mug, someone in an orange sweater typing.
void office()
{
  using namespace px;
  constexpr int FLOOR = 68;
  rect(0, 0, SCENE_W, FLOOR, N1);
  rect(0, FLOOR - 1, SCENE_W, 1, N3);
  rect(0, FLOOR, SCENE_W, H - FLOOR, NIGHT);
  // window: morning sky, two drifting clouds, treetops
  constexpr int X = 70, Y = 5, WW = 66, WH = 32;
  for (int y = 0; y < WH; y++) rect(X, Y + y, WW, 1, y < 12 ? W3 : y < 22 ? W4 : W5);
  for (int c = 0; c < 2; c++) {
    int cx = (frame_no / 24 + c * 46) % (WW + 24) - 12, cy = Y + 6 + c * 7;
    for (int k = 0; k < 16; k++) {
      int x = X + cx + k, h = k < 3 || k > 12 ? 1 : k < 6 || k > 10 ? 2 : 4;
      if (x >= X && x < X + WW) rect(x, cy - h, 1, h + 1, N6);
    }
  }
  for (int k = 0; k < WW; k++) {
    int h = 6 + (int)(3 * sinf(k * 0.35f) + 2 * sinf(k * 0.13f + 1));
    rect(X + k, Y + WH - h, 1, h, G2);
    set(X + k, Y + WH - h, G3);
  }
  rect(X - 2, Y - 2, WW + 4, 2, D3), rect(X - 2, Y + WH, WW + 4, 2, D3);
  rect(X - 2, Y, 2, WH, D3), rect(X + WW, Y, 2, WH, D3), rect(X + WW / 2 - 1, Y, 2, WH, D3);
  // shelf with books
  rect(4, 12, 26, FLOOR - 12, D2);
  for (int s = 0; s < 3; s++) {
    int base = 28 + s * 18;
    rect(6, base - 14, 22, 14, NIGHT);
    static const uint8_t BC[] = { U1, R2, G2, F2, P1, C2, N4 };
    for (int k = 0, x = 7; x < 26; k++) {
      int w = 2 + (s * 5 + k * 7) % 3, h = 8 + (s * 3 + k * 5) % 5;
      rect(x, base - h, w, h, BC[(s * 2 + k) % 7]);
      x += w + 1;
    }
  }
  // desk: top, drawers on the left, a leg on the right
  rect(36, 43, 66, 3, D3), rect(36, 43, 66, 1, F2);
  rect(38, 46, 22, FLOOR - 47, D2);
  for (int k = 0; k < 3; k++) rect(40, 48 + k * 7, 18, 5, D1), rect(47, 50 + k * 7, 4, 1, N5);
  rect(97, 46, 3, FLOOR - 47, D2);
  // screen with lines of text that scroll, keyboard, mug
  rect(42, 22, 20, 17, N4), rect(60, 24, 4, 13, N5);
  rect(50, 39, 6, 2, N3), rect(45, 41, 16, 2, N4);
  for (int k = 0; k < 5; k++) rect(61, 25 + k * 2, 2, 1, (frame_no / 8 + k) % 3 ? C3 : C1);
  rect(82, 41, 14, 2, N5);
  rect(69, 36, 7, 7, M2), rect(76, 38, 2, 3, M2);
  steam(71, 34);
  // chair, then the person on it, facing the screen
  limb(133, 28, 130, 49, 4, N4);
  rect(106, 53, 26, 3, N4), rect(117, 56, 3, 7, N3), rect(106, 63, 26, 2, N3);
  rect(105, 65, 3, 2, N5), rect(117, 65, 3, 2, N5), rect(129, 65, 3, 2, N5);
  int breathe = (frame_no / 24) % 2, tap = (running && (frame_no / 4) % 5 < 2) ? 1 : 0;
  limb(121, 49, 103, 50, 5, U2);
  limb(103, 50, 101, 63, 4, U2);
  rect(93, 65, 10, 2, N5);
  limb(119, 27 + breathe, 123, 47, 10, O1);        // back
  limb(122, 49, 104, 50, 6, U1);
  limb(104, 50, 98, 63, 5, U1);
  rect(90, 65, 11, 2, N6);
  rect(114, 19 + breathe, 5, 6, S3);
  disc(114, 14 + breathe, 5, S3);
  uint8_t hair = theme::naturalScenes() ? D1 : C2;
  rect(110, 8 + breathe, 11, 4, hair), rect(115, 9 + breathe, 6, 8, hair);
  set(110, 13 + breathe, NIGHT);                   // eye
  limb(118, 29 + breathe, 111, 39, 4, F3);         // arm to the keyboard
  limb(111, 39, 97, 39 + tap, 4, F3);
  rect(92, 39 + tap, 5, 3, S3);
  // plant, and the shoes that wait for the walk
  rect(154, 56, 14, FLOOR - 56, R2), rect(153, 54, 16, 3, R1);
  for (int k = 0; k < 7; k++) {
    float a = -2.75f + k * 0.4f;
    for (int j = 0; j < 20; j++) {
      int x = 161 + (int)(cosf(a) * j * 0.8f), y = 53 - (int)(fabsf(sinf(a)) * j * 1.5f) + j * j / 22;
      rect(x, y, 2, 2, (j + k) % 3 ? G3 : G2);
    }
  }
  rect(138, 65, 10, 2, M2), rect(139, 63, 5, 2, M2), rect(138, 67, 10, 1, N6);
  // floor lamp, off: it is day
  rect(190, 18, 2, FLOOR - 19, N4), rect(184, FLOOR - 2, 14, 1, N5);
  for (int y = 0; y < 8; y++) rect(187 - y, 10 + y, 8 + y * 2, 1, y < 7 ? F2 : F4);
}

// The VFD theme's park: the walker stays in the middle and the world passes by, near things faster than far ones.
void park(float dist)
{
  using namespace px;
  constexpr int PATH = 64;
  auto wrap = [](float v, int span) { int r = (int)v % span; return r < 0 ? r + span : r; };
  for (int y = 0; y < 46; y++) rect(0, y, SCENE_W, 1, y < 12 ? W1 : y < 24 ? W2 : y < 36 ? W3 : W4);
  disc(164, 17, 9, F4), disc(164, 17, 6, F5);
  for (int c = 0; c < 3; c++) {
    int cx = SCENE_W + 20 - wrap(dist * 0.08f + c * 85, SCENE_W + 40), cy = 9 + c * 6;
    rect(cx, cy, 20, 2, N5), rect(cx + 4, cy - 2, 11, 2, N6), rect(cx + 7, cy - 3, 5, 1, N6);
  }
  for (int x = 0; x < SCENE_W; x++) {  // skyline, hills
    float far = x + dist * 0.15f;
    int b = (int)far / 9, top = 33 - (b * 37 % 11);
    if (b * 13 % 5) rect(x, top, 1, 46 - top, N2);
    if (b * 13 % 5 && (int)far % 3 == 1 && b % 2) set(x, top + 4, F4), set(x, top + 8, F4);
    float hx = x + dist * 0.3f;
    int h = 41 + (int)(3 * sinf(hx * 0.045f) + 2 * sinf(hx * 0.11f));
    rect(x, h, 1, PATH - h, G1);
  }
  for (int t = 0; t < 4; t++) {  // trees
    int x = SCENE_W + 30 - wrap(dist * 0.6f + t * 69, SCENE_W + 60), h = 34 + t * 5 % 7;
    rect(x - 1, h, 4, PATH - h - 2, D2);
    disc(x, h - 8, 11, G2), disc(x + 8, h - 3, 8, G2), disc(x - 8, h - 2, 7, G2);
    disc(x - 2, h - 11, 6, G3);
  }
  {  // a bench and a lamp post
    int x = SCENE_W + 40 - wrap(dist, 420);
    rect(x, 51, 26, 2, D3), rect(x, 55, 26, 2, D3), rect(x + 3, 51, 2, PATH - 51, N4), rect(x + 21, 51, 2, PATH - 51, N4);
    x += 60;
    rect(x, 26, 2, PATH - 26, N4), rect(x - 2, 20, 6, 6, N5), rect(x - 1, 21, 4, 4, F5);
  }
  rect(0, PATH, SCENE_W, H - PATH, S2);
  rect(0, PATH, SCENE_W, 1, S3);
  for (int k = 0; k < 14; k++) rect(SCENE_W - wrap(dist + k * 17, SCENE_W + 6), PATH + 3 + k * 7 % 6, 3, 1, S1);  // pebbles
}

// ---------------------------------------------------------------------------------------------------------------------
// The machines' scenes: a picture, and what moves on it
// ---------------------------------------------------------------------------------------------------------------------

// mug = the rim on the sitting picture, ground = where the shoes stand on the park path (canvas px, measured on the
// converted pictures); cw x ch = a machine pixel; fat as in walker(). The walker wears the colors of the person in the
// sitting picture: sweater and its shade, trousers and the leg behind, skin, hair, shoes; outlined = a black line around.
struct MachineMove {
  const char *sit, *walk;
  int mug_x, mug_y, ground;
  int cw, ch, fat;
  uint32_t sweater, shade, leg, leg2, skin, hair, shoe;
  bool outlined;
};
const MachineMove MACHINE_MOVE[] = {
  { "movesit_c64", "movewalk_c64", 49, 62, 138, 4, 2, 1,
    0x9A6759, 0x6F4F25, 0x6C5EB5, 0x352879, 0xB8C76F, 0x433900, 0xFFFFFF, true },
  { "movesit_amiga", "movewalk_amiga", 163, 64, 142, 2, 2, 0,
    0xDD6622, 0x994411, 0x4466AA, 0x223366, 0xDDAA88, 0x332222, 0xEEEEEE, true },
  { "movesit_atari", "movewalk_atari", 94, 80, 142, 4, 2, 1,
    0xC66C48, 0x9C4A2C, 0x5070C8, 0x3850A0, 0xFCE08C, 0x404040, 0xECECEC, false },
};

uint16_t C(int r, int g, int b) { return px::rgb(r, g, b); }

void puffs(const MachineMove &m, theme::Id id)
{
  if (!m.mug_x) return;
  for (int i = 0; i < 3; i++) {
    float p = ((frame_no + i * 16) % 48) / 48.0f;
    if (p > 0.9f) continue;
    int x = m.mug_x + (i - 1) * 5 + (int)(sinf(p * 6.28f + i * 2.0f) * 3), y = m.mug_y - 4 - (int)(p * 24);
    x -= x % m.cw, y -= y % m.ch;
    uint16_t c = id == theme::AMIGA ? (p < 0.3f ? C(255, 255, 255) : p < 0.6f ? C(204, 204, 221) : C(136, 136, 170))
                 : id == theme::C64 ? (p < 0.55f ? C(255, 255, 255) : C(149, 149, 149)) : C(236, 236, 236);
    vfd::rect(x, y, id == theme::AMIGA ? 3 * m.cw : m.cw, id == theme::ATARI ? m.ch : 2 * m.ch, c);
  }
}

// Back and forth along the path of the picture.
void pacer(const MachineMove &m, float dist)
{
  constexpr int FROM = 22, TO = SCENE_W - 24, SPAN = TO - FROM;
  int at = (int)dist % (2 * SPAN), dir = at < SPAN ? 1 : -1;
  int x = FROM + (at < SPAN ? at : 2 * SPAN - at);
  px::clear(px::CLR);
  walker(x, m.ground / 2, dist * STRIDE, dir, m.fat, px::D1);
  if (m.outlined) outline(x - 24, 0, x + 24, px::H);
  auto hex = [](uint32_t c) { return px::rgb(c >> 16, (c >> 8) & 255, c & 255); };
  uint16_t color[px::COLORS] = { 0 };
  color[px::O1] = hex(m.sweater), color[px::F2] = hex(m.shade), color[px::U1] = hex(m.leg), color[px::U2] = hex(m.leg2);
  color[px::S3] = hex(m.skin), color[px::D1] = hex(m.hair), color[px::N6] = hex(m.shoe);
  uint16_t *cv = vfd::canvas();
  int mx = ~(m.cw / 2 - 1);  // px pixels are 2 x 2
  for (int y = 0; y < px::H; y++)
    for (int xx = max(0, x - 24); xx < min((int)px::W, x + 24); xx++) {
      uint8_t i = px::buf[y][xx & mx];
      if (i == px::CLR) continue;
      uint16_t *d = cv + 2 * y * vfd::W + 2 * xx;
      d[0] = d[1] = d[vfd::W] = d[vfd::W + 1] = color[i];
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Panel on the right, and the line along the bottom
// ---------------------------------------------------------------------------------------------------------------------

const char *label() { return moving ? L("MOVE!", "HAREKET!") : L("SITTING", "OTURMA"); }

void panel(theme::Id id, const char *corner)
{
  using namespace vfd;
  const int x0 = SCENE_W * 2 + (id == theme::VFD ? 0 : 6), x = x0 + 12, pw = 180;
  uint16_t ink, light, trough;  // the phase, the big text, the empty bar
  switch (id) {
    case theme::C64: ink = moving ? C(184, 199, 111) : C(154, 210, 132), light = C(255, 255, 255), trough = C(68, 68, 68); break;
    case theme::AMIGA: ink = moving ? C(255, 153, 0) : C(238, 238, 255), light = C(255, 255, 255), trough = C(85, 85, 102); break;
    case theme::ATARI: ink = moving ? C(184, 252, 184) : C(252, 188, 148), light = C(236, 236, 236), trough = C(68, 68, 68); break;
    default: ink = moving ? HOT : LIT, light = LIT, trough = GHOST; break;
  }
  if (id == theme::AMIGA) {  // half-bright window over the picture, bevelled
    uint16_t *cv = canvas();
    for (int yy = 0; yy < stripY(); yy++) {
      bool path = moving && yy >= 126;  // the path runs on behind it, too light for the small text
      for (int xx = x0; xx < vfd::W; xx++) {
        uint16_t &c = cv[yy * vfd::W + xx];
        c = path ? (c >> 2) & 0x39E7 : (c >> 1) & 0x7BEF;
      }
    }
    rect(x0, 0, 2, stripY(), C(153, 153, 170));
  } else {
    rect(x0, 0, vfd::W - x0, stripY(), id == theme::VFD ? BG : 0);
  }
  int lx = text(label(), x, 12, 2, id == theme::VFD ? Ink{ ink, moving ? HOTH : HALO } : Ink{ ink });
  if (running) {
    for (int k = 0; k < 7; k++) rect(lx + 8 + k, 12 + k, 1, 14 - 2 * k, light);
  } else {
    uint16_t c = id == theme::AMIGA ? light : DIM;
    rect(lx + 8, 12, 4, 14, c), rect(lx + 16, 12, 4, 14, c);
  }
  if (corner && *corner) text(corner, 628 - textWidth(corner, 2), 12, 2, id == theme::AMIGA ? Ink{ light } : DIM_INK);
  char digits[8];
  uint32_t secs = Move_LeftS();
  snprintf(digits, sizeof(digits), "%02lu:%02lu", (unsigned long)(secs / 60), (unsigned long)(secs % 60));
  if (id == theme::VFD) seg(digits, x + 2, 36, 32, 52, 7, 6, running ? Ink{ LIT, HALO, GHOST } : Ink{ LIT, NONE, GHOST });
  else MachineDigits_Draw(digits, x + 4, 36, id == theme::ATARI ? 24 : 32, id == theme::ATARI ? 50 : 49, id == theme::ATARI ? 8 : 4);
  uint32_t total = moving ? MOVE_MS : SIT_MS;
  int grid = id == theme::ATARI ? 8 : id == theme::C64 ? 4 : 2;
  int fill = (int)((uint64_t)(total - left_ms) * pw / total) / grid * grid;
  rect(x, 98, pw, 6, trough);
  rect(x, 98, fill, 6, ink);
  text(L("25 SIT + 5 MOVE", "25 OTUR, 5 YÜRÜ"), x, 111, 2, id == theme::VFD ? DIM_INK : Ink{ ink });
  Ink small = id == theme::AMIGA ? Ink{ light } : DIM_INK;
  text(running ? L("TAP: PAUSE", "DOKUN: DURDUR") : L("TAP: START", "DOKUN: BAŞLAT"), x, 133, 1, small);
  const char *hold = L("HOLD: RESET", "BASILI: SIFIRLA");
  text(hold, x + pw - textWidth(hold, 1), 133, 1, small);
}

// Why: what the study found, in the past tense, with where it is from and how small it was.
void why(theme::Id id)
{
  using namespace vfd;
  uint16_t ground = id == theme::C64 ? C(53, 40, 121) : id == theme::AMIGA ? C(0, 85, 170) : id == theme::ATARI ? C(0, 24, 92) : BG;
  uint16_t ink = id == theme::VFD ? LIT : C(255, 255, 255);
  uint16_t soft = id == theme::VFD ? DIM : id == theme::C64 ? C(112, 164, 178) : id == theme::AMIGA ? C(170, 204, 238) : C(252, 188, 148);
  const int y = stripY();
  rect(0, y, vfd::W, vfd::H - y, ground);
  rect(0, y, vfd::W, id == theme::VFD ? 1 : 2, id == theme::VFD ? GHOST : soft);
  text(moving ? L("WALKING BREAKS LOWERED BLOOD PRESSURE TOO", "YÜRÜYÜŞ MOLALARI TANSİYONU DA DÜŞÜRDÜ")
              : L("WALKING 5 MIN EVERY 30 MIN CUT BLOOD SUGAR", "30 DK'DA 5 DK YÜRÜYÜŞ KAN ŞEKERİNİ DÜŞÜRDÜ"),
       10, y + 6, 2, Ink{ ink });
  const char *study = "COLUMBIA 2023", *people = L("11 ADULTS", "11 YETİŞKİN");
  text(study, 631 - textWidth(study, 1), y + 4, 1, Ink{ soft });
  text(people, 631 - textWidth(people, 1), y + 14, 1, Ink{ soft });
}

}  // namespace

void Move_Draw(const char *corner_text)
{
  static float dist = 0;
  frame_no++;
  if (running && moving) dist += STEP;
  if (dist > 1e5f) dist = 0;
  const theme::Id id = theme::current();
  bool drawn = false;
  if (id != theme::VFD) {
    const MachineMove &m = MACHINE_MOVE[id - theme::C64];
    drawn = RetroPicture_Draw(moving ? m.walk : m.sit);
    if (drawn && moving) pacer(m, dist);
    else if (drawn) puffs(m, id);
  }
  if (!drawn) {
    px::clear(px::NIGHT);
    if (moving) {
      park(dist);
      walker(96, 70, dist * STRIDE, 1, 0, theme::naturalScenes() ? px::D1 : px::C2);
    } else {
      office();
    }
    px::present();
  }
  panel(id, corner_text);
  why(id);
}

#endif
