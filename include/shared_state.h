#pragma once

// State shared between the Arduino loop task (owner of sensors / settings) and the
// AsyncTCP task (web handlers). Everything goes through copies taken under one mutex;
// slow actions requested by the web side are queued and executed by the loop.

#include <stdint.h>

#include "app_settings.h"
#include "scd41.h"
#include "sensor_settings.h"

struct LiveSnapshot {
  Co2Reading reading;
  bool hasData = false;
  SensorStatus status = SensorStatus::Starting;
  char lastError[64] = "";
  uint32_t errorCount = 0;
  uint64_t serial = 0;
  uint32_t measuringSinceMs = 0;
};

struct FrcStatus {
  enum State : uint8_t { None, Pending, Ok, Failed } state = None;
  uint16_t targetPpm = 0;
  int16_t correctionPpm = 0;
  uint32_t atMs = 0;
  char error[64] = "";
};

enum class PendingAction : uint8_t { None, Reboot, Portal };

namespace shared {

void begin(const AppSettings &app, const SensorSettings &sensor);

// --- loop side ---
void publishLive(const Scd41 &sensor);
// Returns true (once) if the web side asked to apply new sensor settings.
bool takePendingSensorSettings(SensorSettings &out);
PendingAction takePendingAction();
// Returns true (once) with the target if a forced recalibration was requested.
bool takePendingFrc(uint16_t &targetPpm);
void setFrcResult(const FrcStatus &r);

// --- any task ---
LiveSnapshot live();
AppSettings app();
SensorSettings sensor();
FrcStatus frc();

// --- web side (values already validated and saved to NVS) ---
void setApp(const AppSettings &s);
void queueSensorSettings(const SensorSettings &s);
void queueAction(PendingAction a, uint32_t delayMs);
void queueFrc(uint16_t targetPpm);

}  // namespace shared
