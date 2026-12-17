#pragma once

// The microphone of the 3.49 bar as a sound level source: ES7210 ADC (MIC1 / MIC2 inputs) on the I2S pins the radio
// already drives (it is a slave on the same MCLK / BCLK / LRCK; its data line is GPIO6). The audio library opens the
// I2S port full duplex, so this only reads the receive side. A task on core 0 reads and runs the DSP (SplDsp.h) while
// measuring is on; levels are dB relative to full scale, the calibration offset is added by the page.

#include <Arduino.h>
#include <driver/i2s_std.h>
#include "../../../hw/i2c_bsp.h"
#include "SplDsp.h"

// Call after Radio_Begin. rx = the radio's receive channel (Radio_RxHandle()).
void Mic_Begin(I2cMasterBus *bus, i2s_chan_handle_t rx);
bool Mic_Ready();            // the ES7210 answered

void Mic_Start();            // power the ADC and start measuring (also clears the maximum)
void Mic_Stop();             // power it down again
bool Mic_Running();

void Mic_SetWeighting(bool a);  // true = A, false = C; takes effect on the next block, the maximum starts over
bool Mic_WeightingA();
void Mic_ClearMax();

float Mic_LevelDb();         // weighted Fast level, dB re full scale
float Mic_MaxDb();           // largest Fast level of the last 10 s
float Mic_BandDb(int i);     // weighted band level, i in 0..spl::BANDS-1
bool Mic_Clipping();         // the input hit full scale in the last second
uint32_t Mic_DspUs();      // filtering time per block (smoothed), microseconds; a block is 25000 us of audio
uint32_t Mic_DspPeakUs();  // the longest block since start
uint32_t Mic_Blocks();       // blocks measured since start (0 = nothing yet)

// Bring-up helpers: the PGA gain step (0..14 = 0, 3, ... 30, 33, 34.5, 36, 37.5 dB), which slot carries the mic
// (0 = MIC1 on the left, 1 = right), and the raw level of both slots (dB re full scale, no weighting).
void Mic_SetGain(int step);
int Mic_Gain();
void Mic_SetChannel(int ch);
int Mic_Channel();
void Mic_RawDb(float out[2]);
