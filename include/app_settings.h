#pragma once

// Application-level settings persisted in NVS (namespace "app").
// Validation helpers are pure functions so they can be unit-tested natively.

#include <stddef.h>
#include <stdint.h>

#include "config.h"

struct AppSettings {
  uint16_t co2Good = DEFAULT_CO2_GOOD;  // below: green
  uint16_t co2Fair = DEFAULT_CO2_FAIR;  // below: yellow
  uint16_t co2Poor = DEFAULT_CO2_POOR;  // below: orange, above: red
  char hostname[33] = DEFAULT_HOSTNAME;
  char tz[64] = DEFAULT_TZ;
  bool readPublic = true;  // GET of readings without password
  uint8_t historyDays = DEFAULT_HISTORY_DAYS;
  uint8_t probeResolution = DEFAULT_PROBE_RESOLUTION;  // DS18B20 bits, 9..12
  uint8_t calWindowMin = DEFAULT_CAL_WINDOW_MIN;      // FRC stability window, minutes
  uint8_t calMaxStdPpm = DEFAULT_CAL_MAX_STD_PPM;    // FRC stability limit, ppm std
};

bool operator==(const AppSettings &a, const AppSettings &b);

constexpr uint16_t CO2_THRESHOLD_MIN = 400;
constexpr uint16_t CO2_THRESHOLD_MAX = 5000;
constexpr uint8_t HISTORY_DAYS_MIN = 1;
constexpr uint8_t HISTORY_DAYS_MAX = 30;
constexpr size_t WEB_PASS_MIN = 8;
constexpr size_t WEB_PASS_MAX = 64;

bool validCo2Thresholds(int32_t good, int32_t fair, int32_t poor);
// RFC 1123 label: 1..32 chars of [a-z0-9-], not starting/ending with '-'
bool validHostname(const char *h);
// POSIX TZ string such as "EST5EDT,M3.2.0,M11.1.0": 3..63 printable chars, no spaces
bool validTz(const char *tz);
bool validHistoryDays(int32_t d);
// 8..64 printable ASCII characters
bool validWebPassword(const char *p);

namespace app_settings {
AppSettings load();
bool save(const AppSettings &s);
}  // namespace app_settings
