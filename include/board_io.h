#pragma once

// BOOT button (long press -> setup portal) and status LEDs.
//
// LEDs (pins in config.h, each optional):
//   Led::System   Wi-Fi state: fast blink = setup portal, slow blink = connecting / lost, off = fine
//   CO2 traffic light (Co2Green / Co2Yellow / Co2Red), driven from main by the CO2 thresholds:
//     green < good <= yellow < fair <= red < poor <= red blinking;
//     green slow blink = warm-up, yellow fast blink alone = sensor error / not answering
//   Led::Probe0.. on = probe OK, fast blink = read errors, off = no probe in the socket
// All blink patterns derive from millis(), so LEDs in the same mode blink in sync.

#include <stdint.h>

#include "config.h"

namespace board_io {

enum class LedMode : uint8_t { Off, On, SlowBlink, FastBlink };

enum Led : uint8_t { System = 0, Co2Green, Co2Yellow, Co2Red, Probe0 };
constexpr uint8_t LED_COUNT = Probe0 + MAX_PROBES;

void begin();
void loop();
void setLed(uint8_t led, LedMode m);
// true exactly once when the button has been held for BUTTON_LONG_PRESS_MS
bool longPressed();

}  // namespace board_io
