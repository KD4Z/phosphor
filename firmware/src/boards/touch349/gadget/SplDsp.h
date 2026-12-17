#pragma once

// Sound level meter DSP: IEC 61672 A and C weighting, the "Fast" (125 ms) detector, the maximum of the last 10 s and a
// bank of half-octave band filters for the spectrum. Mono 16 bit samples at 48 kHz in, levels in dB relative to full scale
// out (the page adds the calibration offset). No Arduino or drawing code, so firmware/test/spl_dsp_test.cpp runs the
// same code on the host.

#include <math.h>
#include <stdint.h>
#include <string.h>

namespace spl {

constexpr int BANDS = 19;           // half octaves, 31.5 Hz .. 16 kHz
constexpr float FS = 48000.0f;
constexpr int BLOCK = 1200;         // samples per result (25 ms)
constexpr int BUCKET_BLOCKS = 4;    // blocks per maximum bucket (100 ms)
constexpr int BUCKETS = 100;        // 10 s of buckets
constexpr float FLOOR_DB = -120.0f;
constexpr float CLIP_LEVEL = 32000;
constexpr int CLIP_HOLD_BLOCKS = 40;  // OVER stays up for 1 s

struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;  // direct form II transposed
  float run(float x)
  {
    float y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
  }
  void clear() { z1 = z2 = 0; }
  // |H| at f Hz
  double mag(double f) const
  {
    double w = 2 * M_PI * f / FS, c1 = cos(w), s1 = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    double nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2);
    double dr = 1 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
    return sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
  }
};

// Analog section (n2 s^2 + n1 s + n0) / (s^2 + d1 s + d0) through the bilinear transform.
inline Biquad bilinear(double n2, double n1, double n0, double d1, double d0)
{
  const double k = 2.0 * FS;
  double b0 = n2 * k * k + n1 * k + n0, b1 = -2 * n2 * k * k + 2 * n0, b2 = n2 * k * k - n1 * k + n0;
  double a0 = k * k + d1 * k + d0, a1 = -2 * k * k + 2 * d0, a2 = k * k - d1 * k + d0;
  Biquad q;
  q.b0 = (float)(b0 / a0);
  q.b1 = (float)(b1 / a0);
  q.b2 = (float)(b2 / a0);
  q.a1 = (float)(a1 / a0);
  q.a2 = (float)(a2 / a0);
  return q;
}

// Pole frequency f (Hz) as the analog value that lands exactly on f after the bilinear transform.
inline double warp(double f) { return 2.0 * FS * tan(M_PI * f / FS); }

constexpr double F1 = 20.598997, F2 = 107.65265, F3 = 737.86223, F4 = 12194.217;

// The weighting is three sections: 20.6 Hz high-pass (both A and C), the 107.7 / 737.9 Hz pair (A only), 12.2 kHz
// low-pass (both). A and C are normalized to 0 dB at 1 kHz.
struct Weighting {
  Biquad hp1, hp23, lp;
  bool a = true;
  float gain = 1;

  void design(bool a_weighting)
  {
    a = a_weighting;
    double w1 = warp(F1), w2 = warp(F2), w3 = warp(F3), w4 = warp(F4);
    hp1 = bilinear(1, 0, 0, 2 * w1, w1 * w1);
    hp23 = bilinear(1, 0, 0, w2 + w3, w2 * w3);
    lp = bilinear(0, 0, w4 * w4, 2 * w4, w4 * w4);
    gain = 1;
    gain = (float)(1.0 / mag(1000.0));
  }
  double mag(double f) const { return gain * hp1.mag(f) * (a ? hp23.mag(f) : 1.0) * lp.mag(f); }
  float run(float x)
  {
    x = hp1.run(x);
    if (a) x = hp23.run(x);
    return lp.run(x) * gain;
  }
  void clear()
  {
    hp1.clear();
    hp23.clear();
    lp.clear();
  }
};

inline float bandCenter(int i) { return 31.5f * powf(2.0f, i * 0.5f); }

inline Biquad bandPass(double f0, double q)
{
  double w0 = 2 * M_PI * f0 / FS, alpha = sin(w0) / (2 * q), a0 = 1 + alpha;
  Biquad b;
  b.b0 = (float)(alpha / a0);
  b.b1 = 0;
  b.b2 = (float)(-alpha / a0);
  b.a1 = (float)(-2 * cos(w0) / a0);
  b.a2 = (float)((1 - alpha) / a0);
  return b;
}

class Meter {
 public:
  Meter() { begin(); }

  void begin()
  {
    wt.design(a_weighting);
    for (int i = 0; i < BANDS; i++) bands[i] = bandPass(bandCenter(i), 2.8);
    reset();
  }

  // The weighting changes between blocks; the maximum starts over.
  void setWeighting(bool a)
  {
    if (a == a_weighting) return;
    a_weighting = a;
    wt.design(a);
    reset();
  }
  bool weightingA() const { return a_weighting; }

  void reset()
  {
    wt.clear();
    for (int i = 0; i < BANDS; i++) {
      bands[i].clear();
      band_db[i] = FLOOR_DB;
      energy[i] = 0;
    }
    power = 0;
    fast_db = FLOOR_DB;
    for (int i = 0; i < BUCKETS; i++) bucket[i] = FLOOR_DB;
    cur_bucket = 0;
    blocks_in_bucket = 0;
    n = 0;
    peak = 0;
    clip_left = 0;
  }

  void feed(const int16_t *x, int count)
  {
    const float alpha = 1.0f - expf(-1.0f / (FS * 0.125f));
    for (int k = 0; k < count; k++) {
      float s = x[k];
      peak = fmaxf(peak, fabsf(s));
      float w = wt.run(s);
      power += (w * w - power) * alpha;
      for (int i = 0; i < BANDS; i++) {
        float y = bands[i].run(w);
        energy[i] += y * y;
      }
      if (++n >= BLOCK) endBlock();
    }
  }

  float fastDb() const { return fast_db; }  // dB re full scale RMS (a full-scale sine is -3 dB)
  float maxDb() const
  {
    float m = FLOOR_DB;
    for (int i = 0; i < BUCKETS; i++) m = fmaxf(m, bucket[i]);
    return m;
  }
  float bandDb(int i) const { return band_db[i]; }
  bool clipping() const { return clip_left > 0; }

 private:
  void endBlock()
  {
    fast_db = 10 * log10f(power / (32768.0f * 32768.0f) + 1e-12f);
    for (int i = 0; i < BANDS; i++) {
      band_db[i] = 10 * log10f(energy[i] / n / (32768.0f * 32768.0f) + 1e-12f);
      energy[i] = 0;
    }
    if (peak >= CLIP_LEVEL) clip_left = CLIP_HOLD_BLOCKS;
    else if (clip_left) clip_left--;
    peak = 0;
    n = 0;
    if (blocks_in_bucket == 0) bucket[cur_bucket] = FLOOR_DB;
    bucket[cur_bucket] = fmaxf(bucket[cur_bucket], fast_db);
    if (++blocks_in_bucket >= BUCKET_BLOCKS) {
      blocks_in_bucket = 0;
      cur_bucket = (cur_bucket + 1) % BUCKETS;
    }
  }

  bool a_weighting = true;
  Weighting wt;
  Biquad bands[BANDS];
  float energy[BANDS];
  volatile float band_db[BANDS];
  float power = 0;
  volatile float fast_db = FLOOR_DB;
  float bucket[BUCKETS];
  int cur_bucket = 0, blocks_in_bucket = 0, n = 0, clip_left = 0;
  float peak = 0;
};

}  // namespace spl
