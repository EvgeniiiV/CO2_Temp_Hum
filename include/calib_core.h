#pragma once

// Forced-recalibration rules without Arduino dependencies (unit-testable natively):
// input validation, stability statistics and the "may we calibrate now" decision.

#include <stddef.h>
#include <stdint.h>

#include "config.h"

namespace calib {

// Reference value accepted for FRC. Outdoor air is ~420 ppm; nothing indoors is
// trustworthy enough above 2000 ppm to calibrate against.
constexpr uint16_t TARGET_MIN_PPM = 350;
constexpr uint16_t TARGET_MAX_PPM = 2000;
inline bool validTarget(int32_t v) { return v >= TARGET_MIN_PPM && v <= TARGET_MAX_PPM; }

// Uninterrupted periodic measurement required before FRC (datasheet minimum is 3 min,
// the spec asks for 5 so the reading has settled after the sensor (re)start).
constexpr uint32_t MIN_RUN_S = 300;

// Stability window (minutes) and the largest standard deviation (ppm) still "stable".
constexpr uint8_t WINDOW_MIN_MIN = 2;
constexpr uint8_t WINDOW_MAX_MIN = 10;
constexpr uint8_t MAX_STD_MIN_PPM = 3;
constexpr uint8_t MAX_STD_MAX_PPM = 50;
inline bool validWindow(int32_t m) { return m >= WINDOW_MIN_MIN && m <= WINDOW_MAX_MIN; }
inline bool validMaxStd(int32_t p) { return p >= MAX_STD_MIN_PPM && p <= MAX_STD_MAX_PPM; }

// SCD41 periodic mode delivers one sample every 5 s.
constexpr uint32_t SAMPLE_PERIOD_S = 5;
// A window counts as covered when at least this share of its samples is present.
inline uint16_t minSamples(uint32_t windowS) { return (uint16_t)(windowS / SAMPLE_PERIOD_S * 4 / 5); }

struct Stats {
  uint16_t n = 0;
  float mean = 0;
  float std = 0;  // population standard deviation
};
Stats stats(const uint16_t *v, size_t n);

enum class Block : uint8_t {
  None,         // ready
  Busy,         // a calibration is already running
  Sensor,       // sensor not measuring / in error
  Run,          // measuring for less than MIN_RUN_S
  FewSamples,   // the stability window is not filled yet
  Unstable,     // std above the limit
};
const char *blockName(Block b);

Block readiness(bool sensorOk, bool busy, uint32_t runS, const Stats &s, uint32_t windowS, float maxStd);

}  // namespace calib
