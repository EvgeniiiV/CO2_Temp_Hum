#pragma once

// Per-socket settings of the DS18B20 probes, persisted in NVS (namespace "probes").
// Name and alarm limits belong to the socket. The offset belongs to the physical probe and
// is kept in the ROM-keyed table (probe_offsets.h); offsetC here is the offset of the probe
// currently in the socket, filled in by the driver.

#include <stddef.h>
#include <stdint.h>

#include "config.h"

constexpr size_t PROBE_NAME_MAX = 47;  // bytes of UTF-8 (about 23 Cyrillic letters)
constexpr float PROBE_OFFSET_MAX = 10.0f;
constexpr float PROBE_T_MIN = -55.0f;
constexpr float PROBE_T_MAX = 125.0f;

struct ProbeSettings {
  char name[PROBE_NAME_MAX + 1] = "";
  float offsetC = 0.0f;  // added to the probe reading
  bool alarmLoEnabled = false;
  float alarmLo = 0.0f;
  bool alarmHiEnabled = false;
  float alarmHi = 30.0f;
  uint64_t rom = 0;  // probe the offset was set for (0 = none seen yet)
};

bool operator==(const ProbeSettings &a, const ProbeSettings &b);

// 1..PROBE_NAME_MAX bytes, no control characters (UTF-8 allowed).
bool validProbeName(const char *n);
bool validProbeOffset(float v);  // -10..+10 C
bool validProbeAlarm(float v);   // -55..+125 C
// Each limit in range; if both are enabled, low < high.
bool validProbeAlarms(bool loOn, float lo, bool hiOn, float hi);

// Default name of socket idx (0-based): "Д1", "Д2", ...
void defaultProbeName(uint8_t idx, char *out, size_t len);

namespace probe_settings {
ProbeSettings load(uint8_t idx);
bool save(uint8_t idx, const ProbeSettings &s);
}  // namespace probe_settings
