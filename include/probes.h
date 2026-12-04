#pragma once

// DS18B20 probe sockets: one probe per 1-Wire pin (PROBE_PINS in config.h).
//
// Each socket runs its own non-blocking cycle every PROBE_POLL_MS:
//   reset/presence -> (detect + configure if needed) -> Convert T ... wait ... -> read scratchpad.
// The longest blocking step is a ROM search (~15 ms), done only when a probe appears or
// after an error. Hot plugging is handled by the presence check of every cycle.

#include <Arduino.h>
#include <OneWire.h>

#include "config.h"
#include "probe_settings.h"

enum class ProbeStatus : uint8_t {
  Absent,    // no presence pulse: socket empty
  Starting,  // probe found, waiting for the first valid sample
  Ok,
  Error,     // probe answers but reads fail (CRC, noise, bad wiring)
};

const char *probeStatusName(ProbeStatus s);

enum class ProbeAlarm : int8_t { Low = -1, None = 0, High = 1 };

struct ProbeReading {
  ProbeStatus status = ProbeStatus::Absent;
  bool hasValue = false;  // tempC valid (last sample is recent enough)
  float tempC = NAN;      // with offset
  float rawC = NAN;       // as measured by the probe
  ProbeAlarm alarm = ProbeAlarm::None;
  uint64_t rom = 0;       // current probe (0 = none)
  uint32_t atMs = 0;
  uint32_t seq = 0;
  uint32_t errors = 0;
  bool multiple = false;  // more than one device on this pin (only the first is used)
  char lastError[40] = "";
};

namespace probes {

void begin(const ProbeSettings settings[MAX_PROBES], uint8_t resolutionBits);
void loop();

// Re-detect probes in all sockets on the next cycle.
void rescan();
void setResolution(uint8_t bits);
// Name/offset/alarms from the UI; the stored ROM binding is kept.
void applySettings(uint8_t idx, const ProbeSettings &s);

const ProbeReading &reading(uint8_t idx);
const ProbeSettings &settings(uint8_t idx);
// Bit i set when settings of socket i changed inside the driver (offset reset on probe swap).
uint32_t takeSettingsChangedMask();

}  // namespace probes
