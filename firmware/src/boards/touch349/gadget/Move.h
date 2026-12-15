#pragma once

// Movement reminder: 25 minutes of sitting, then 5 minutes on your feet, over and over. Fixed on purpose: a short walk
// every half hour is the rhythm that was tested (Duran et al., Med Sci Sports Exerc 2023, Columbia University: 5 min of
// walking every 30 min lowered blood sugar and blood pressure against sitting all day; 11 adults). While sitting the
// page shows someone at a desk, while moving the same person walks in a park; every theme has its own two scenes.
// Tap starts / pauses, long press resets. It keeps running on other pages; Gadget.cpp opens this page when it is time.

#include <Arduino.h>

enum class MoveEvent : uint8_t { None, GetUp, SitDown };

void Move_Draw(const char *corner_text);  // advances one frame (call every ~50 ms) and draws
void Move_Tap();
void Move_Start();
void Move_Reset(bool beep = true);
void Move_Skip();        // three seconds to the next change (tests, screenshots)
MoveEvent Move_Tick();   // every loop, on any page; reports a change of phase once
bool Move_Running();
bool Move_Moving();      // the five minutes
uint32_t Move_LeftS();
