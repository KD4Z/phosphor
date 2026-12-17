#ifdef BOARD_TOUCH349

#include "Mic.h"

// Register sequence after Espressif's ES7210 driver (esp_codec_dev, Apache-2.0): slave mode, 12.288 MHz MCLK, 48 kHz,
// 16 bit I2S, MIC1 and MIC2 on (MIC3 listens to the speaker amplifier and stays off).
#define ES7210_ADDR 0x40
#define R_RESET 0x00
#define R_CLOCK_OFF 0x01
#define R_MAINCLK 0x02
#define R_POWER_DOWN 0x06
#define R_OSR 0x07
#define R_MODE 0x08
#define R_TIME0 0x09
#define R_TIME1 0x0A
#define R_SDP1 0x11
#define R_SDP2 0x12
#define R_HPF34_2 0x20
#define R_HPF34_1 0x21
#define R_HPF12_1 0x22
#define R_HPF12_2 0x23
#define R_ANALOG 0x40
#define R_BIAS12 0x41
#define R_BIAS34 0x42
#define R_GAIN1 0x43
#define R_POWER1 0x47
#define R_POWER12 0x4B
#define R_POWER34 0x4C


static I2cMasterBus *bus = nullptr;
static i2c_master_dev_handle_t adc = nullptr;
static i2s_chan_handle_t rx = nullptr;
static volatile bool ready = false, running = false, want_a = true, clear_pending = false;
static volatile int gain_step = 8, channel = 0;  // 24 dB to start with
static uint8_t off_reg = 0x3f;
static volatile uint32_t blocks = 0, dsp_us = 0, dsp_peak_us = 0;  // time spent filtering one block
static volatile float raw_db[2] = { -120, -120 };

static spl::Meter meter;
static volatile float level_db = spl::FLOOR_DB, max_db = spl::FLOOR_DB, band_db[spl::BANDS];
static volatile bool clip = false;

static bool wr(uint8_t reg, uint8_t val) { return bus->i2c_write_buff(adc, reg, &val, 1) == ESP_OK; }

static uint8_t rd(uint8_t reg)
{
  uint8_t v = 0;
  bus->i2c_read_buff(adc, reg, &v, 1);
  return v;
}

static bool upd(uint8_t reg, uint8_t mask, uint8_t val) { return wr(reg, (rd(reg) & ~mask) | (mask & val)); }

static bool micSelect()
{
  bool ok = true;
  for (int i = 0; i < 4; i++) ok &= upd(R_GAIN1 + i, 0x10, 0x00);
  ok &= wr(R_POWER12, 0xff);
  ok &= wr(R_POWER34, 0xff);
  ok &= upd(R_CLOCK_OFF, 0x0b, 0x00);
  ok &= wr(R_POWER12, 0x00);
  for (int i = 0; i < 2; i++) {  // MIC1, MIC2
    ok &= upd(R_GAIN1 + i, 0x10, 0x10);
    ok &= upd(R_GAIN1 + i, 0x0f, gain_step);
  }
  ok &= wr(R_SDP2, 0x00);  // two slots, no TDM
  return ok;
}

static bool adcStart()
{
  bool ok = wr(R_CLOCK_OFF, off_reg);
  ok &= wr(R_POWER_DOWN, 0x00);
  ok &= wr(R_ANALOG, 0x43);
  for (int i = 0; i < 4; i++) ok &= wr(R_POWER1 + i, 0x08);
  ok &= micSelect();
  ok &= wr(R_ANALOG, 0x43);
  ok &= wr(R_RESET, 0x71);
  ok &= wr(R_RESET, 0x41);
  return ok;
}

static bool adcStop()
{
  bool ok = true;
  for (int i = 0; i < 4; i++) ok &= wr(R_POWER1 + i, 0xff);
  ok &= wr(R_POWER12, 0xff);
  ok &= wr(R_POWER34, 0xff);
  ok &= wr(R_ANALOG, 0xc0);
  ok &= wr(R_CLOCK_OFF, 0x7f);
  ok &= wr(R_POWER_DOWN, 0x07);
  return ok;
}

static bool adcOpen()
{
  i2c_device_config_t cfg = {};
  cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  cfg.device_address = ES7210_ADDR;
  cfg.scl_speed_hz = 300000;
  if (i2c_master_bus_add_device(bus->Get_I2cBusHandle(), &cfg, &adc) != ESP_OK) return false;
  bool ok = wr(R_RESET, 0xff);
  delay(5);
  ok &= wr(R_RESET, 0x41);
  ok &= wr(R_CLOCK_OFF, 0x3f);
  ok &= wr(R_TIME0, 0x30);
  ok &= wr(R_TIME1, 0x30);
  ok &= wr(R_HPF12_2, 0x2a);
  ok &= wr(R_HPF12_1, 0x0a);
  ok &= wr(R_HPF34_2, 0x0a);
  ok &= wr(R_HPF34_1, 0x2a);
  ok &= upd(R_MODE, 0x01, 0x00);  // slave: the ESP32 drives the clocks
  ok &= wr(R_ANALOG, 0x43);
  ok &= wr(R_BIAS12, 0x70);       // mic bias 2.87 V
  ok &= wr(R_BIAS34, 0x70);
  ok &= wr(R_OSR, 0x20);
  ok &= wr(R_MAINCLK, 0xc1);      // 12.288 MHz / 48 kHz
  ok &= micSelect();
  ok &= upd(R_SDP1, 0xe0, 0x60);  // 16 bit
  ok &= upd(R_SDP1, 0x03, 0x00);  // I2S format
  off_reg = rd(R_CLOCK_OFF);
  ok &= adcStop();                // quiet until a measurement starts
  return ok;
}

static void micTask(void *)
{
  static int16_t raw[spl::BLOCK * 2], mono[spl::BLOCK];
  bool was_running = false;
  int settle = 0;
  for (;;) {
    if (!running) {
      was_running = false;
      vTaskDelay(pdMS_TO_TICKS(30));
      continue;
    }
    if (!was_running) {  // stale DMA data from before the ADC was on
      was_running = true;
      size_t n;
      for (int i = 0; i < 40 && i2s_channel_read(rx, raw, sizeof(raw), &n, 0) == ESP_OK && n; i++) {
      }
      meter.reset();
      blocks = 0;
      dsp_us = dsp_peak_us = 0;
      settle = 24000;  // the ADC pops when it powers up: the first half second is not measured
    }
    size_t got = 0;
    if (i2s_channel_read(rx, raw, sizeof(raw), &got, 100) != ESP_OK || got < 4) {  // a station change reconfigures I2S
      vTaskDelay(pdMS_TO_TICKS(5));
      continue;
    }
    int frames = got / 4;
    if (settle > 0) {
      settle -= frames;
      continue;
    }
    double e[2] = { 0, 0 };
    int ch = channel ? 1 : 0;
    for (int i = 0; i < frames; i++) {
      mono[i] = raw[2 * i + ch];
      e[0] += (double)raw[2 * i] * raw[2 * i];
      e[1] += (double)raw[2 * i + 1] * raw[2 * i + 1];
    }
    for (int c = 0; c < 2; c++) raw_db[c] = 10 * log10f((float)(e[c] / frames) / (32768.0f * 32768.0f) + 1e-12f);
    if (clear_pending) {
      clear_pending = false;
      meter.reset();
    }
    meter.setWeighting(want_a);
    uint32_t t0 = micros();
    meter.feed(mono, frames);
    uint32_t us = micros() - t0;
    dsp_us = dsp_us ? (dsp_us * 7 + us) / 8 : us;  // smoothed
    if (us > dsp_peak_us) dsp_peak_us = us;
    level_db = meter.fastDb();
    max_db = meter.maxDb();
    for (int i = 0; i < spl::BANDS; i++) band_db[i] = meter.bandDb(i);
    clip = meter.clipping();
    blocks = blocks + 1;
  }
}

void Mic_Begin(I2cMasterBus *i2c, i2s_chan_handle_t rx_handle)
{
  bus = i2c;
  rx = rx_handle;
  if (!rx) {
    Serial.println("mic: no I2S receive channel");
    return;
  }
  ready = adcOpen();
  Serial.println(ready ? "mic: ES7210 ready" : "mic: ES7210 not answering");
  // Core 0: Wi-Fi, the network stack and the radio decoder live there, and the radio is paused while measuring; core 1 keeps
  // loop() (screen, touch, web requests) to itself
  xTaskCreatePinnedToCore(micTask, "mic", 6144, nullptr, 2, nullptr, 0);
}

bool Mic_Ready() { return ready; }

void Mic_Start()
{
  if (!ready || running) return;
  adcStart();
  delay(20);
  running = true;
}

void Mic_Stop()
{
  if (!running) return;
  running = false;
  delay(40);  // the task is past its read
  adcStop();
  level_db = max_db = spl::FLOOR_DB;
}

bool Mic_Running() { return running; }

void Mic_SetWeighting(bool a) { want_a = a; }
bool Mic_WeightingA() { return want_a; }
void Mic_ClearMax() { clear_pending = true; }

float Mic_LevelDb() { return level_db; }
float Mic_MaxDb() { return max_db; }
float Mic_BandDb(int i) { return i >= 0 && i < spl::BANDS ? band_db[i] : spl::FLOOR_DB; }
bool Mic_Clipping() { return clip; }
uint32_t Mic_Blocks() { return blocks; }
uint32_t Mic_DspUs() { return dsp_us; }
uint32_t Mic_DspPeakUs() { return dsp_peak_us; }

void Mic_SetGain(int step)
{
  gain_step = constrain(step, 0, 14);
  if (ready) {
    upd(R_GAIN1, 0x0f, gain_step);
    upd(R_GAIN1 + 1, 0x0f, gain_step);
  }
}
int Mic_Gain() { return gain_step; }
void Mic_SetChannel(int ch) { channel = ch ? 1 : 0; }
int Mic_Channel() { return channel; }
void Mic_RawDb(float out[2])
{
  out[0] = raw_db[0];
  out[1] = raw_db[1];
}

#endif
