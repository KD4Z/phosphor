// Host test of the sound level meter DSP (gadget/SplDsp.h):
//   g++ -std=c++11 -O2 -Wall -o /tmp/spl_dsp_test firmware/test/spl_dsp_test.cpp && /tmp/spl_dsp_test
#include <stdio.h>
#include <vector>
#include "../src/boards/touch349/gadget/SplDsp.h"

static int fails = 0;
static void check(bool ok, const char *what, double got, double want)
{
  if (!ok) {
    fails++;
    printf("FAIL %s: got %.2f, want %.2f\n", what, got, want);
  }
}

// IEC 61672-1 nominal weighting (dB); tolerance is wider at the ends, where the bilinear transform bends the curve.
struct Row { double f, a, c, tol; };
static const Row IEC[] = {
  { 31.5, -39.4, -3.0, 0.7 }, { 63, -26.2, -0.8, 0.5 }, { 125, -16.1, -0.2, 0.5 }, { 250, -8.6, 0.0, 0.5 },
  { 500, -3.2, 0.0, 0.5 },    { 1000, 0.0, 0.0, 0.3 },  { 2000, 1.2, -0.2, 0.5 },  { 4000, 1.0, -0.8, 0.7 },
  { 8000, -1.1, -3.0, 1.0 },  { 16000, -6.6, -8.5, 3.5 },
};

// RMS of a sine through the whole chain, in dB re full scale, from the Fast detector after 2 s.
static float sineDb(spl::Meter &m, double f, double amp, double seconds = 2)
{
  std::vector<int16_t> b(spl::BLOCK);
  long total = (long)(seconds * spl::FS), done = 0;
  while (done < total) {
    for (int i = 0; i < spl::BLOCK; i++) b[i] = (int16_t)lrint(amp * sin(2 * M_PI * f * (done + i) / spl::FS));
    m.feed(b.data(), spl::BLOCK);
    done += spl::BLOCK;
  }
  return m.fastDb();
}

int main()
{
  for (int a = 0; a < 2; a++) {
    spl::Weighting w;
    w.design(a);
    for (const Row &r : IEC) {
      double db = 20 * log10(w.mag(r.f)), want = a ? r.a : r.c;
      char name[40];
      snprintf(name, sizeof(name), "%s weighting %.1f Hz", a ? "A" : "C", r.f);
      check(fabs(db - want) <= r.tol, name, db, want);
    }
  }

  // the whole chain, in float: 1 kHz at 10000 peak = 10000/sqrt2 rms
  spl::Meter m;
  m.setWeighting(false);
  double ref = 20 * log10(10000 / sqrt(2.0) / 32768.0);
  float c1k = sineDb(m, 1000, 10000);
  check(fabs(c1k - ref) < 0.3, "C 1 kHz level", c1k, ref);
  m.setWeighting(true);
  float a1k = sineDb(m, 1000, 10000);
  check(fabs(a1k - ref) < 0.3, "A 1 kHz level", a1k, ref);
  m.reset();
  float a100 = sineDb(m, 100, 10000);
  check(fabs((a100 - ref) - (-19.1)) < 0.7, "A 100 Hz in the float chain", a100 - ref, -19.1);

  // band filters: a sine at a band's centre lands in that band at about its own level (a half octave band passes ~ 1/Q)
  for (int i = 0; i < spl::BANDS; i += 3) {
    spl::Meter c;
    c.setWeighting(false);
    sineDb(c, spl::bandCenter(i), 10000, 1.5);
    int best = 0;
    for (int k = 1; k < spl::BANDS; k++) if (c.bandDb(k) > c.bandDb(best)) best = k;
    char name[40];
    snprintf(name, sizeof(name), "band %d peaks at its centre", i);
    check(best == i, name, best, i);
    spl::Weighting cw;  // the bands see the C weighted signal
    cw.design(false);
    float own = c.bandDb(i) - ref - 20 * log10(cw.mag(spl::bandCenter(i)));
    snprintf(name, sizeof(name), "band %d gain near 0 dB", i);
    check(fabs(own) < 1.5, name, own, 0);
  }

  // skirts: a 1 kHz tone (band 10) is 8.6 / 18.7 / 26 dB down in the bands 1 / 2 / 3 steps away
  {
    spl::Meter c;
    c.setWeighting(false);
    sineDb(c, 1000, 10000, 1.5);
    int mid = 10;
    static const double want[3] = { -8.6, -18.7, -26.4 };
    for (int d = 1; d <= 3; d++)
      for (int s = -1; s <= 1; s += 2) {
        char name[48];
        snprintf(name, sizeof(name), "skirt %+d steps from 1 kHz", s * d);
        double rel = c.bandDb(mid + s * d) - c.bandDb(mid);
        check(fabs(rel - want[d - 1]) < 3.0, name, rel, want[d - 1]);
      }
  }

  // aliasing: a 5.6 kHz tone must not show up in the low bands, which run at 6 kHz (it would fold to 400 Hz)
  {
    spl::Meter c;
    c.setWeighting(false);
    sineDb(c, 5600, 10000, 1.5);
    for (int i = 0; i <= 8; i++) {
      char name[48];
      snprintf(name, sizeof(name), "band %d free of a 5.6 kHz alias", i);
      check(c.bandDb(i) - c.bandDb(15) < -45, name, c.bandDb(i) - c.bandDb(15), -45);
    }
  }

  // maximum: a burst stays for 10 s, then drops out
  spl::Meter x;
  x.setWeighting(false);
  sineDb(x, 1000, 20000, 0.5);
  float burst = x.maxDb();
  sineDb(x, 1000, 100, 9);
  check(x.maxDb() > burst - 0.5, "max holds the burst for 9 s", x.maxDb(), burst);
  sineDb(x, 1000, 100, 3);  // the detector's own tail is inside the window too
  check(x.maxDb() < burst - 30, "max forgets it after 10 s", x.maxDb(), burst - 30);

  // clipping flag
  spl::Meter y;
  sineDb(y, 1000, 32700, 0.3);
  check(y.clipping(), "clipping seen", 0, 1);
  sineDb(y, 1000, 1000, 1.5);
  check(!y.clipping(), "clipping flag clears", 1, 0);

  printf(fails ? "%d FAILED\n" : "all ok\n", fails);
  return fails != 0;
}
