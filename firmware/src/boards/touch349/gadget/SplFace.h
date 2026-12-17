#pragma once

// The sound level page (Mode::Spl): the microphone as a sound level meter. Large digits with the weighted level, the
// maximum of the last 10 s, A / C weighting buttons and a peak-hold spectrum of 19 half-octave bands. Measuring starts
// with a tap (and pauses the radio, which resumes when the page is left); hold the digits to calibrate against a
// reference meter. See Mic.h for the capture and SplDsp.h for the DSP.

#include <Arduino.h>

void SplFace_Begin();            // loads the saved weighting and calibration; call after Mic_Begin
void SplFace_Draw();
void SplFace_Tap(int x, int y);
void SplFace_Hold(int x, int y);
void SplFace_Tick();             // every loop: ends the measurement (and gives the radio back) when the page is left
uint32_t SplFace_FrameMs();
// HTTP /cmd name=spl: start | stop | a | c | cal<dB the reference meter reads now> | offset<dB> | gain<0..14> | ch<0|1>;
// answers with the state as JSON.
String SplFace_Command(const String &arg);
