#pragma once

// Non-blocking wrapper for the SCD41 (periodic measurement mode, new value every 5 s).
// Handles retries, re-initialisation after repeated errors and applying settings from NVS.

#include <Arduino.h>
#include <SensirionI2cScd4x.h>
#include <Wire.h>

#include "sensor_settings.h"

struct Co2Reading {
  uint16_t co2Ppm = 0;
  float tempC = NAN;
  float rhPct = NAN;
  uint32_t atMs = 0;  // millis() of the reading
  uint32_t seq = 0;   // increments with every new valid reading
  bool warmup = false;  // taken within the warm-up window after (re)start: keep out of history
};

enum class SensorStatus : uint8_t {
  Starting,  // first initialisation / warm-up, no data yet
  Ok,        // periodic measurement running, data fresh
  Error,     // read errors, recovering
  Missing,   // sensor does not answer on I2C
};

const char *sensorStatusName(SensorStatus s);

class Scd41 {
 public:
  // The driver owns the bus pins so it can run I2C bus recovery after failures.
  void begin(TwoWire &wire, int sdaPin, int sclPin, uint32_t freqHz, const SensorSettings &s);
  // Call often from loop(). While measuring it does at most two ~1 ms I2C transactions.
  // (Re)initialisation blocks ~0.5 s (stop_periodic_measurement), with back-off.
  void loop();

  // Apply new settings: stops measurement (~500 ms), writes changed values to the
  // sensor RAM (never persist_settings), restarts measurement.
  bool applySettings(const SensorSettings &s);
  // Forced recalibration to a known CO2 concentration (sensor in fresh outdoor air: ~420).
  // Requires >= FRC_MIN_RUN_MS of uninterrupted periodic measurement. Blocks ~1 s
  // (stop 500 ms + FRC 400 ms), then restarts measurement. The correction is kept by
  // the sensor itself. On success correctionPpm is the applied shift.
  bool forceRecalibration(uint16_t targetPpm, int16_t &correctionPpm);
  static constexpr uint32_t FRC_MIN_RUN_MS = 180000;
  bool frcReady() const { return state_ == State::Measuring && millis() - measuringSince_ >= FRC_MIN_RUN_MS; }

  // Force re-initialisation on the next loop().
  void requestReinit() { reinitRequested_ = true; }

  SensorStatus status() const { return status_; }
  const Co2Reading &last() const { return last_; }
  bool hasData() const { return last_.seq > 0; }
  uint64_t serial() const { return serial_; }
  const char *lastError() const { return lastError_; }
  uint32_t errorCount() const { return totalErrors_; }
  // millis() when periodic measurement was (re)started; used for FRC readiness.
  uint32_t measuringSinceMs() const { return measuringSince_; }
  const SensorSettings &settings() const { return settings_; }

 private:
  enum class State : uint8_t { Init, Measuring };

  bool initSensor();
  bool writeSettingsIdle();
  void noteError(const char *what, int16_t err);
  void enterRecovery(const char *why);

  SensirionI2cScd4x dev_;
  TwoWire *wire_ = nullptr;
  int sda_ = -1;
  int scl_ = -1;
  uint32_t freqHz_ = 100000;
  SensorSettings settings_;
  State state_ = State::Init;
  SensorStatus status_ = SensorStatus::Starting;
  Co2Reading last_;
  uint64_t serial_ = 0;
  char lastError_[64] = "";

  uint32_t nextInitAt_ = 0;
  uint8_t initFailures_ = 0;
  uint8_t consecutiveErrors_ = 0;
  uint32_t totalErrors_ = 0;
  uint32_t lastPoll_ = 0;
  uint32_t lastDataAt_ = 0;
  uint32_t measuringSince_ = 0;
  bool reinitRequested_ = false;
};
