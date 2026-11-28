#pragma once

// BOOT button (long press -> setup portal) and on-board status LED.
//
// LED patterns, highest priority first:
//   fast blink (5 Hz)         setup portal active
//   double flash every 2 s    CO2 sensor error / missing
//   slow blink (1 Hz)         Wi-Fi connecting / lost
//   off                       everything fine (no light in the living room at night)

#include <stdint.h>

namespace board_io {

enum class LedMode : uint8_t { Off, SlowBlink, FastBlink, DoubleFlash };

void begin();
void loop();
void setLed(LedMode m);
// true exactly once when the button has been held for BUTTON_LONG_PRESS_MS
bool longPressed();

}  // namespace board_io
