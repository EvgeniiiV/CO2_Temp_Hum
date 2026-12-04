#include "board_io.h"

#include <Arduino.h>

static constexpr uint32_t BUTTON_LONG_PRESS_MS = 3000;
static constexpr uint32_t DEBOUNCE_MS = 30;

static int8_t g_pins[board_io::LED_COUNT];
static board_io::LedMode g_modes[board_io::LED_COUNT];
static bool g_longPress = false;

void board_io::begin() {
  pinMode(BUTTON_PIN, INPUT_PULLUP);  // GPIO0 has an external pull-up on DevKit boards too
  g_pins[System] = LED_PIN;
  g_pins[Co2Green] = CO2_LED_GREEN_PIN;
  g_pins[Co2Yellow] = CO2_LED_YELLOW_PIN;
  g_pins[Co2Red] = CO2_LED_RED_PIN;
  for (uint8_t i = 0; i < MAX_PROBES; i++) g_pins[Probe0 + i] = PROBE_LED_PINS[i];
  for (uint8_t i = 0; i < LED_COUNT; i++) {
    g_modes[i] = LedMode::Off;
    if (g_pins[i] < 0) continue;
    pinMode(g_pins[i], OUTPUT);
    digitalWrite(g_pins[i], LOW);
  }
}

void board_io::setLed(uint8_t led, LedMode m) {
  if (led < LED_COUNT) g_modes[led] = m;
}

bool board_io::longPressed() {
  const bool v = g_longPress;
  g_longPress = false;
  return v;
}

static bool ledLevel(board_io::LedMode m, uint32_t now) {
  switch (m) {
    case board_io::LedMode::Off: return false;
    case board_io::LedMode::On: return true;
    case board_io::LedMode::SlowBlink: return (now % 1000) < 500;
    case board_io::LedMode::FastBlink: return (now % 200) < 100;
  }
  return false;
}

void board_io::loop() {
  const uint32_t now = millis();
  for (uint8_t i = 0; i < LED_COUNT; i++) {
    if (g_pins[i] >= 0) digitalWrite(g_pins[i], ledLevel(g_modes[i], now) ? HIGH : LOW);
  }

  static bool stable = false;  // pressed (debounced)
  static bool lastRaw = false;
  static uint32_t rawSince = 0, pressedSince = 0;
  static bool reported = false;

  const bool raw = digitalRead(BUTTON_PIN) == LOW;
  if (raw != lastRaw) {
    lastRaw = raw;
    rawSince = now;
  }
  if (raw != stable && now - rawSince >= DEBOUNCE_MS) {
    stable = raw;
    if (stable) {
      pressedSince = now;
      reported = false;
    }
  }
  if (stable && !reported && now - pressedSince >= BUTTON_LONG_PRESS_MS) {
    reported = true;
    g_longPress = true;
  }
}
