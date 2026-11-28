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

bool shared::takePendingFrc(uint16_t &targetPpm) {
  Lock l;
  if (g_frc.state != FrcStatus::Pending) return false;
  targetPpm = g_frc.targetPpm;
  return true;  // stays Pending until setFrcResult()
}

void shared::setFrcResult(const FrcStatus &r) {
  Lock l;
  g_frc = r;
}

FrcStatus shared::frc() {
  Lock l;
  return g_frc;
}

void shared::queueFrc(uint16_t targetPpm) {
  Lock l;
  g_frc = FrcStatus();
  g_frc.state = FrcStatus::Pending;
  g_frc.targetPpm = targetPpm;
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
