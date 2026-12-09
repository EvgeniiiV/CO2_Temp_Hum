#pragma once

// Calibration support: the last ~10 minutes of raw SCD41 CO2 samples (for the stability
// check and the live chart) and the calibration log kept in /calib.json.
// Samples and the log are written by the loop task and read by web handlers (mutex inside).

#include <stddef.h>
#include <stdint.h>

#include "calib_core.h"

namespace calib {

struct Sample {
  uint32_t atMs;  // millis() of the reading
  uint16_t co2;
};
// 10 minutes at 5 s plus slack for timing jitter.
constexpr size_t SAMPLE_CAPACITY = WINDOW_MAX_MIN * 60 / SAMPLE_PERIOD_S + 12;

struct LogEntry {
  uint32_t ts = 0;          // Unix time, 0 = clock was not set
  uint16_t targetPpm = 0;   // reference value
  uint16_t beforePpm = 0;   // sensor mean over the stability window, 0 = unknown
  int16_t correctionPpm = 0;
  bool ok = false;
  char error[48] = "";
};
constexpr size_t LOG_CAPACITY = 30;  // oldest entries are dropped

// Mount LittleFS before; loads the log.
void begin();

// --- loop task ---
void addSample(uint16_t co2, uint32_t atMs);
// Measurement restarted (settings change, FRC, re-init): old samples no longer count.
void clearSamples();
void appendLog(const LogEntry &e);

// --- any task ---
// Copies the samples (oldest first), returns the count.
size_t samples(Sample *out, size_t max);
// Statistics of the samples taken within the last windowS seconds.
Stats windowStats(uint32_t windowS);
// Copies the log, newest first; returns the count.
size_t readLog(LogEntry *out, size_t max);

}  // namespace calib
