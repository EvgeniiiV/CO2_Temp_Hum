#include "board_io.h"

#include <Arduino.h>

#include "config.h"

static constexpr uint32_t BUTTON_LONG_PRESS_MS = 3000;
static constexpr uint32_t DEBOUNCE_MS = 30;

static board_io::LedMode g_mode = board_io::LedMode::Off;
static bool g_longPress = false;

void board_io::begin() {
  pinMode(BUTTON_PIN, INPUT_PULLUP);  // GPIO0 has an external pull-up on DevKit boards too
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
}

void board_io::setLed(LedMode m) { g_mode = m; }

bool board_io::longPressed() {
  const bool v = g_longPress;
  g_longPress = false;
  return v;
}

static bool ledLevel(board_io::LedMode m, uint32_t now) {
  switch (m) {
    case board_io::LedMode::Off: return false;
    case board_io::LedMode::SlowBlink: return (now % 1000) < 500;
    case board_io::LedMode::FastBlink: return (now % 200) < 100;
    case board_io::LedMode::DoubleFlash: {
      const uint32_t t = now % 2000;
      return t < 100 || (t >= 250 && t < 350);
    }
  }
  return false;
}

void board_io::loop() {
  const uint32_t now = millis();
  digitalWrite(LED_PIN, ledLevel(g_mode, now) ? HIGH : LOW);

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
