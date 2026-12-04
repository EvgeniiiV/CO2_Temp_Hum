#pragma once

// Measurement history: one record per minute (mean of the 5 s samples).
//
// - RAM ring buffer of the last 24 h (HISTORY_RING_RECORDS).
// - Flash: /hist/YYYYMMDD.bin (UTC date), appended every HISTORY_FLUSH_MS and before a
//   planned reboot, so an unplanned power loss costs at most ~15 min.
// - Nothing is written before the clock is set (NTP). Until then records carry seconds
//   since boot and are converted to Unix time on the first sync; then the last 24 h are
//   loaded from flash in front of them.
// - Files older than the configured retention are deleted, the oldest ones also when the
//   filesystem runs low.
//
// Producer (loop task): add*/loop/flush/reset. Readers (web task): read/info - thread-safe.

#include <stddef.h>
#include <stdint.h>

#include "history_core.h"

#define HISTORY_RING_RECORDS 1440               // 24 h
#define HISTORY_FLUSH_MS (15UL * 60UL * 1000UL)
#define HISTORY_MIN_FREE_BYTES (48UL * 1024UL)  // keep this much LittleFS space free

namespace history {

struct Info {
  bool timeValid = false;
  uint32_t ringRecords = 0;
  uint32_t files = 0;
  uint32_t bytes = 0;
  uint32_t oldestTs = 0;      // oldest record on flash or in RAM
  uint32_t lastFlushTs = 0;   // newest record on flash
  uint32_t writeErrors = 0;
  // Lowest one-minute CO2 mean of the last 7 days (what ASC aims at 420 ppm).
  uint16_t co2Min7d = 0;      // 0 = no data yet
  uint32_t co2Min7dTs = 0;
  float co2Min7dDays = 0;     // how many days of data the minimum is based on
};

void begin();
void addAir(uint16_t co2, float tempC, float rhPct);
void addProbe(uint8_t idx, float tempC);
void loop();
// Write not-yet-saved records now (planned reboot / OTA). Safe to call any time.
void flush();
// Delete all files and RAM history.
void reset();

// Records with afterTs < ts <= toTs in ascending order, at most max. Returns the count;
// call again with afterTs = last returned ts until it returns 0. Empty before the clock is set.
size_t read(uint32_t afterTs, uint32_t toTs, hist::Record *out, size_t max);
Info info();

}  // namespace history
