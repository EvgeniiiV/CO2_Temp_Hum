#include "scd41.h"

#include <math.h>

#include "i2c_recovery.h"
#include "log.h"

static const char *TAG = "scd41";

// Sensirion drivers return 0 on success (their NO_ERROR macro is private to the .cpp).
static constexpr int16_t SCD_OK = 0;

// Timing (SCD41 periodic mode delivers a value every 5 s).
static constexpr uint32_t POLL_INTERVAL_MS = 1000;    // data-ready check period
static constexpr uint32_t MIN_DATA_GAP_MS = 3000;     // no point polling long before a new value can exist
static constexpr uint32_t DATA_TIMEOUT_MS = 15000;    // ~3 missed values -> recover
static constexpr uint8_t MAX_CONSECUTIVE_ERRORS = 3;  // read retries before re-init
// A failed init with the sensor absent costs only ~60 ms (the driver returns before its
// 500 ms stop delay), so a short back-off cap keeps recovery after re-plugging quick.
static constexpr uint32_t INIT_BACKOFF_MIN_MS = 1000;
static constexpr uint32_t INIT_BACKOFF_MAX_MS = 10000;
// Samples right after (re)start read low (observed 1180 -> 1265 -> 1297 -> 1309 ppm).
static constexpr uint32_t WARMUP_MS = 20000;

const char *sensorStatusName(SensorStatus s) {
  switch (s) {
    case SensorStatus::Starting: return "starting";
    case SensorStatus::Ok: return "ok";
    case SensorStatus::Error: return "error";
    case SensorStatus::Missing: return "missing";
  }
  return "?";
}

void Scd41::begin(TwoWire &wire, int sdaPin, int sclPin, uint32_t freqHz, const SensorSettings &s) {
  wire_ = &wire;
  sda_ = sdaPin;
  scl_ = sclPin;
  freqHz_ = freqHz;
  wire.begin(sdaPin, sclPin, freqHz);
  wire.setTimeOut(50);  // ms; a disconnected/stuck bus must not hang the loop
  settings_ = s;
  dev_.begin(wire, SCD41_I2C_ADDR_62);
  state_ = State::Init;
  status_ = SensorStatus::Starting;
  nextInitAt_ = millis();
}

void Scd41::noteError(const char *what, int16_t err) {
  char msg[40];
  errorToString(err, msg, sizeof(msg));
  snprintf(lastError_, sizeof(lastError_), "%s: %s", what, msg);
  totalErrors_++;
}

void Scd41::enterRecovery(const char *why) {
  LOGW(TAG, "recovering (%s), last error: %s", why, lastError_);
  state_ = State::Init;
  status_ = SensorStatus::Error;
  consecutiveErrors_ = 0;
  nextInitAt_ = millis();
}

bool Scd41::writeSettingsIdle() {
  // Write only values that differ from what the sensor reports. Everything here lives
  // in sensor RAM; persist_settings is never used (EEPROM is rated for ~2000 writes).
  int16_t err;

  float curOff = NAN;
  err = dev_.getTemperatureOffset(curOff);
  if (err != SCD_OK || fabsf(curOff - settings_.tempOffsetC) > 0.01f) {
    err = dev_.setTemperatureOffset(settings_.tempOffsetC);
    if (err != SCD_OK) { noteError("set temp offset", err); return false; }
    LOGI(TAG, "temperature offset set to %.2f C", settings_.tempOffsetC);
  }

  uint16_t curAlt = 0xFFFF;
  err = dev_.getSensorAltitude(curAlt);
  if (err != SCD_OK || curAlt != settings_.altitudeM) {
    err = dev_.setSensorAltitude(settings_.altitudeM);
    if (err != SCD_OK) { noteError("set altitude", err); return false; }
    LOGI(TAG, "altitude set to %u m", settings_.altitudeM);
  }

  uint16_t curAsc = 0xFFFF;
  err = dev_.getAutomaticSelfCalibrationEnabled(curAsc);
  if (err != SCD_OK || (curAsc != 0) != settings_.ascEnabled) {
    err = dev_.setAutomaticSelfCalibrationEnabled(settings_.ascEnabled ? 1 : 0);
    if (err != SCD_OK) { noteError("set ASC", err); return false; }
    LOGI(TAG, "ASC %s", settings_.ascEnabled ? "enabled" : "disabled");
  }

  uint16_t curTgt = 0;
  err = dev_.getAutomaticSelfCalibrationTarget(curTgt);
  if (err != SCD_OK || curTgt != settings_.ascTargetPpm) {
    err = dev_.setAutomaticSelfCalibrationTarget(settings_.ascTargetPpm);
    if (err != SCD_OK) { noteError("set ASC target", err); return false; }
    LOGI(TAG, "ASC target set to %u ppm", settings_.ascTargetPpm);
  }
  return true;
}

bool Scd41::initSensor() {
  int16_t err;
  // No wakeUp(): the sensor is never put into power-down, and wake_up is not ACKed by
  // design, which only produces a core I2C error log line.
  dev_.stopPeriodicMeasurement();  // fails harmlessly if already idle; blocks 500 ms
  err = dev_.reinit();             // reload settings from EEPROM -> known clean state
  if (err != SCD_OK) { noteError("reinit", err); return false; }

  err = dev_.getSerialNumber(serial_);
  if (err != SCD_OK) { noteError("serial", err); return false; }

  SCD4xSensorVariant variant;
  if (dev_.getSensorVariant(variant) == SCD_OK &&
      (variant & SCD4X_SENSOR_VARIANT_MASK) != SCD4X_SENSOR_VARIANT_SCD41) {
    LOGW(TAG, "sensor variant 0x%04x is not SCD41, ASC target may be unsupported", (unsigned)variant);
  }

  if (!writeSettingsIdle()) return false;

  err = dev_.startPeriodicMeasurement();
  if (err != SCD_OK) { noteError("start", err); return false; }

  LOGI(TAG, "serial %04x%08lx, periodic measurement started (offset %.2f C, alt %u m, ASC %s/%u ppm)",
       (unsigned)(serial_ >> 32), (unsigned long)(serial_ & 0xFFFFFFFFUL), settings_.tempOffsetC,
       settings_.altitudeM, settings_.ascEnabled ? "on" : "off", settings_.ascTargetPpm);
  const uint32_t now = millis();
  measuringSince_ = now;
  lastDataAt_ = now;
  lastPoll_ = now;
  consecutiveErrors_ = 0;
  return true;
}

bool Scd41::applySettings(const SensorSettings &s) {
  settings_ = s;
  if (state_ != State::Measuring) return true;  // will be applied by the next init
  dev_.stopPeriodicMeasurement();
  const bool ok = writeSettingsIdle();
  const int16_t err = dev_.startPeriodicMeasurement();
  if (!ok || err != SCD_OK) {
    if (err != SCD_OK) noteError("start", err);
    enterRecovery("apply settings failed");
    return false;
  }
  measuringSince_ = millis();
  lastDataAt_ = measuringSince_;
  return true;
}

bool Scd41::forceRecalibration(uint16_t targetPpm, int16_t &correctionPpm) {
  if (!frcReady()) {
    snprintf(lastError_, sizeof(lastError_), "FRC: sensor must measure >= %lu s first",
             (unsigned long)(FRC_MIN_RUN_MS / 1000));
    return false;
  }
  dev_.stopPeriodicMeasurement();  // FRC is only accepted in idle mode; blocks 500 ms
  uint16_t raw = 0xFFFF;
  int16_t err = dev_.performForcedRecalibration(targetPpm, raw);
  bool ok = false;
  if (err != SCD_OK) {
    noteError("FRC", err);
  } else if (raw == 0xFFFF) {
    snprintf(lastError_, sizeof(lastError_), "FRC rejected by sensor");
    totalErrors_++;
  } else {
    correctionPpm = (int16_t)((int32_t)raw - 0x8000);
    ok = true;
    LOGW(TAG, "FRC to %u ppm done, correction %+d ppm", targetPpm, correctionPpm);
  }
  err = dev_.startPeriodicMeasurement();
  if (err != SCD_OK) {
    noteError("start", err);
    enterRecovery("restart after FRC failed");
    return false;
  }
  measuringSince_ = millis();
  lastDataAt_ = measuringSince_;
  return ok;
}

void Scd41::loop() {
  const uint32_t now = millis();

  if (reinitRequested_) {
    reinitRequested_ = false;
    enterRecovery("requested");
  }

  if (state_ == State::Init) {
    if ((int32_t)(now - nextInitAt_) < 0) return;
    if (initSensor()) {
      state_ = State::Measuring;
      initFailures_ = 0;
      return;  // status becomes Ok with the first valid sample
    }
    // exponential back-off so a missing sensor doesn't block the loop every pass
    if (initFailures_ < 8) initFailures_++;
    uint32_t backoff = INIT_BACKOFF_MIN_MS << (initFailures_ - 1);
    if (backoff > INIT_BACKOFF_MAX_MS) backoff = INIT_BACKOFF_MAX_MS;
    // A slave reset mid-transfer (e.g. VDD pulled while it was phantom-powered through
    // SDA/SCL) can hold SDA low forever; clock it free before the next attempt.
    const I2cLineState lines = i2cRecoverBus(*wire_, sda_, scl_, freqHz_);
    nextInitAt_ = millis() + backoff;
    status_ = SensorStatus::Missing;
    LOGW(TAG, "init failed (%s), lines before recovery SDA=%d SCL=%d, retry in %lu s", lastError_,
         lines.sdaHigh, lines.sclHigh, (unsigned long)(backoff / 1000));
    return;
  }

  // --- Measuring ---
  if (now - lastDataAt_ > DATA_TIMEOUT_MS) {
    snprintf(lastError_, sizeof(lastError_), "no data for %lu s", (unsigned long)((now - lastDataAt_) / 1000));
    totalErrors_++;
    enterRecovery("data timeout");
    return;
  }
  if (now - lastDataAt_ < MIN_DATA_GAP_MS || now - lastPoll_ < POLL_INTERVAL_MS) return;
  lastPoll_ = now;

  bool ready = false;
  int16_t err = dev_.getDataReadyStatus(ready);
  if (err == SCD_OK && !ready) return;

  uint16_t co2 = 0;
  float t = NAN, rh = NAN;
  if (err == SCD_OK) err = dev_.readMeasurement(co2, t, rh);
  if (err != SCD_OK) {
    noteError("read", err);
    consecutiveErrors_++;
    LOGW(TAG, "%s (%u/%u)", lastError_, consecutiveErrors_, MAX_CONSECUTIVE_ERRORS);
    if (status_ == SensorStatus::Ok) status_ = SensorStatus::Error;
    if (consecutiveErrors_ >= MAX_CONSECUTIVE_ERRORS) enterRecovery("read errors");
    return;
  }

  lastDataAt_ = now;
  consecutiveErrors_ = 0;
  // CO2 = 0 can be reported for the first sample after start: not a measurement
  if (co2 == 0 || isnan(t) || isnan(rh)) {
    LOGD(TAG, "discarding empty sample");
    return;
  }
  last_.co2Ppm = co2;
  last_.tempC = t;
  last_.rhPct = rh;
  last_.atMs = now;
  last_.warmup = now - measuringSince_ < WARMUP_MS;
  last_.seq++;
  status_ = SensorStatus::Ok;
  lastError_[0] = '\0';
}
