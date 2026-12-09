#pragma once

// State shared between the Arduino loop task (owner of sensors / settings) and the
// AsyncTCP task (web handlers). Everything goes through copies taken under one mutex;
// slow actions requested by the web side are queued and executed by the loop.

#include <stdint.h>

#include "app_settings.h"
#include "probe_settings.h"
#include "probes.h"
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
  ProbeReading probes[MAX_PROBES];
};

struct FrcStatus {
  enum State : uint8_t { None, Pending, Ok, Failed } state = None;
  uint16_t targetPpm = 0;
  uint16_t beforePpm = 0;  // sensor mean over the stability window when requested, 0 = unknown
  int16_t correctionPpm = 0;
  uint32_t atMs = 0;
  char error[64] = "";
};

enum class PendingAction : uint8_t { None, Reboot, Portal, HistoryReset };

namespace shared {

void begin(const AppSettings &app, const SensorSettings &sensor);

// --- loop side ---
void publishLive(const Scd41 &sensor);
// Returns true (once) if the web side asked to apply new sensor settings.
bool takePendingSensorSettings(SensorSettings &out);
PendingAction takePendingAction();
// Returns true (once per request) if new settings for probe socket idx are waiting.
bool takePendingProbeSettings(uint8_t idx, ProbeSettings &out);
bool takePendingRescan();
// The driver changed or applied probe settings: refresh the copy the web side reads.
void setProbeSettings(uint8_t idx, const ProbeSettings &s);
// Returns true with the request if a forced recalibration is waiting (stays pending until
// setFrcResult()).
bool takePendingFrc(FrcStatus &req);
void setFrcResult(const FrcStatus &r);

// --- any task ---
LiveSnapshot live();
AppSettings app();
SensorSettings sensor();
FrcStatus frc();
ProbeSettings probeSettings(uint8_t idx);

// --- web side (values already validated and saved to NVS) ---
void setApp(const AppSettings &s);
void queueSensorSettings(const SensorSettings &s);
void queueAction(PendingAction a, uint32_t delayMs);
// Returns false if a calibration is already pending.
bool queueFrc(uint16_t targetPpm, uint16_t beforePpm);
void queueProbeSettings(uint8_t idx, const ProbeSettings &s);
void queueRescan();

}  // namespace shared
