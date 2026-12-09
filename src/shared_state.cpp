#include "shared_state.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string.h>

static SemaphoreHandle_t g_mtx = nullptr;
static LiveSnapshot g_live;
static AppSettings g_app;
static SensorSettings g_sensor;
static bool g_sensorPending = false;
static PendingAction g_action = PendingAction::None;
static uint32_t g_actionAt = 0;
static FrcStatus g_frc;
static ProbeSettings g_probeSettings[MAX_PROBES];
static bool g_probePending[MAX_PROBES] = {};
static bool g_rescan = false;

namespace {
struct Lock {
  Lock() { xSemaphoreTake(g_mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(g_mtx); }
};
}  // namespace

void shared::begin(const AppSettings &app, const SensorSettings &sensor) {
  g_mtx = xSemaphoreCreateMutex();
  g_app = app;
  g_sensor = sensor;
}

void shared::publishLive(const Scd41 &s) {
  LiveSnapshot n;
  n.reading = s.last();
  n.hasData = s.hasData();
  n.status = s.status();
  strlcpy(n.lastError, s.lastError(), sizeof(n.lastError));
  n.errorCount = s.errorCount();
  n.serial = s.serial();
  n.measuringSinceMs = s.measuringSinceMs();
  for (uint8_t i = 0; i < MAX_PROBES; i++) n.probes[i] = probes::reading(i);
  Lock l;
  g_live = n;
}

bool shared::takePendingSensorSettings(SensorSettings &out) {
  Lock l;
  if (!g_sensorPending) return false;
  g_sensorPending = false;
  out = g_sensor;
  return true;
}

PendingAction shared::takePendingAction() {
  Lock l;
  if (g_action == PendingAction::None || (int32_t)(millis() - g_actionAt) < 0) return PendingAction::None;
  const PendingAction a = g_action;
  g_action = PendingAction::None;
  return a;
}

bool shared::takePendingFrc(FrcStatus &req) {
  Lock l;
  if (g_frc.state != FrcStatus::Pending) return false;
  req = g_frc;
  return true;  // stays Pending until setFrcResult()
}

void shared::setFrcResult(const FrcStatus &r) {
  Lock l;
  g_frc = r;
}

bool shared::takePendingProbeSettings(uint8_t idx, ProbeSettings &out) {
  Lock l;
  if (idx >= MAX_PROBES || !g_probePending[idx]) return false;
  g_probePending[idx] = false;
  out = g_probeSettings[idx];
  return true;
}

bool shared::takePendingRescan() {
  Lock l;
  const bool r = g_rescan;
  g_rescan = false;
  return r;
}

void shared::setProbeSettings(uint8_t idx, const ProbeSettings &s) {
  Lock l;
  if (idx < MAX_PROBES && !g_probePending[idx]) g_probeSettings[idx] = s;
}

ProbeSettings shared::probeSettings(uint8_t idx) {
  Lock l;
  return g_probeSettings[idx < MAX_PROBES ? idx : 0];
}

void shared::queueProbeSettings(uint8_t idx, const ProbeSettings &s) {
  Lock l;
  if (idx >= MAX_PROBES) return;
  g_probeSettings[idx] = s;
  g_probePending[idx] = true;
}

void shared::queueRescan() {
  Lock l;
  g_rescan = true;
}

FrcStatus shared::frc() {
  Lock l;
  return g_frc;
}

bool shared::queueFrc(uint16_t targetPpm, uint16_t beforePpm) {
  Lock l;
  if (g_frc.state == FrcStatus::Pending) return false;
  g_frc = FrcStatus();
  g_frc.state = FrcStatus::Pending;
  g_frc.targetPpm = targetPpm;
  g_frc.beforePpm = beforePpm;
  return true;
}

LiveSnapshot shared::live() {
  Lock l;
  return g_live;
}

AppSettings shared::app() {
  Lock l;
  return g_app;
}

SensorSettings shared::sensor() {
  Lock l;
  return g_sensor;
}

void shared::setApp(const AppSettings &s) {
  Lock l;
  g_app = s;
}

void shared::queueSensorSettings(const SensorSettings &s) {
  Lock l;
  g_sensor = s;
  g_sensorPending = true;
}

void shared::queueAction(PendingAction a, uint32_t delayMs) {
  Lock l;
  g_action = a;
  g_actionAt = millis() + delayMs;
}
