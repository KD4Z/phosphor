#pragma once
#include <Arduino.h>
#include "Tempest.h"

// The Tempest page in all four looks (VFD, C64, Amiga, 2600): temperature trend as a faint watermark behind the text,
// the temperature, a compass rose with the wind, humidity / dew point / pressure and the rain figures.
// span: 0 = 12 h of trend (6 h either side of now), 1 = 24 h, 2 = none.
void TempestFace_Draw(const TempestNow &now, const TempestTrend &trend, int span, const String &station);
// Shown when the page is opened before a token and station are saved.
void TempestFace_Setup(const char *address);
