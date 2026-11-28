#pragma once

// SCD41 compensation / calibration settings, persisted in NVS.
// Pure data + validation (no Arduino dependencies) so it can be unit-tested natively.

#include <stdint.h>

#include "config.h"

struct SensorSettings {
  float tempOffsetC = DEFAULT_TEMP_OFFSET_C;    // subtracted by the sensor from its raw temperature
  uint16_t altitudeM = DEFAULT_ALTITUDE_M;      // pressure compensation
  bool ascEnabled = DEFAULT_ASC_ENABLED;        // automatic self-calibration
  uint16_t ascTargetPpm = DEFAULT_ASC_TARGET_PPM;  // ASC baseline (fresh air) concentration
};

inline bool operator==(const SensorSettings &a, const SensorSettings &b) {
  return a.tempOffsetC == b.tempOffsetC && a.altitudeM == b.altitudeM && a.ascEnabled == b.ascEnabled &&
         a.ascTargetPpm == b.ascTargetPpm;
}

// Limits from the SCD4x datasheet / library documentation.
constexpr float TEMP_OFFSET_MIN_C = 0.0f;   // recommended range 0..20 C
constexpr float TEMP_OFFSET_MAX_C = 20.0f;
constexpr uint16_t ALTITUDE_MAX_M = 3000;   // valid input 0..3000 m
constexpr uint16_t ASC_TARGET_MIN_PPM = 380;  // sane outdoor-air range
constexpr uint16_t ASC_TARGET_MAX_PPM = 500;

inline bool validTempOffset(float v) { return v >= TEMP_OFFSET_MIN_C && v <= TEMP_OFFSET_MAX_C; }
inline bool validAltitude(int32_t v) { return v >= 0 && v <= ALTITUDE_MAX_M; }
inline bool validAscTarget(int32_t v) { return v >= ASC_TARGET_MIN_PPM && v <= ASC_TARGET_MAX_PPM; }

namespace settings {
// Load from NVS; invalid or missing values fall back to defaults.
SensorSettings loadSensor();
// Save to NVS (only changed keys are written). Returns false on NVS error.
bool saveSensor(const SensorSettings &s);
}  // namespace settings
