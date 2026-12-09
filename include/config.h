#pragma once

// Compile-time hardware and default configuration.
// Runtime-changeable settings live in NVS (Preferences) and override the defaults below.

#include <stdint.h>

// ---------- Logging ----------
// 0 = error, 1 = warn, 2 = info, 3 = debug
#define LOG_LEVEL 2
#define SERIAL_BAUD 115200
// Period of the heap / filesystem health log line.
#define HEALTH_LOG_PERIOD_MS (60UL * 1000UL)

// ---------- I2C (SCD41) ----------
#define I2C_SDA_PIN 21
#define I2C_SCL_PIN 22
#define I2C_FREQ_HZ 100000  // SCD41 supports up to 400 kHz; 100 kHz is safer on breadboard wires

// ---------- DS18B20 probes ----------
// One probe per pin ("socket"), so a probe and its LED always belong to a physical connector.
// Each data line needs its own 4.7 kOhm pull-up to 3.3 V; probes powered from VDD (not parasitic).
// Do not use strapping pins (0, 2, 5, 12, 15) or input-only pins (34-39).
// To add a socket: append a data pin and an LED pin (-1 = no LED) and raise MAX_PROBES.
#define MAX_PROBES 2
constexpr int8_t PROBE_PINS[MAX_PROBES] = {4, 16};
constexpr int8_t PROBE_LED_PINS[MAX_PROBES] = {25, 26};
#define PROBE_POLL_MS 5000
#define DEFAULT_PROBE_RESOLUTION 12  // bits, 9..12 (conversion 94..750 ms)

// ---------- Buttons / LEDs ----------
#define BUTTON_PIN 0     // BOOT button, active low, read only after boot
#define LED_PIN 2        // system LED (Wi-Fi / portal); on-board on some DevKits, optional
// CO2 "traffic light" (external LEDs, each via 330 Ohm..1 kOhm to GND). -1 = not fitted.
#define CO2_LED_GREEN_PIN 27
#define CO2_LED_YELLOW_PIN 32
#define CO2_LED_RED_PIN 33

// ---------- Time ----------
#define DEFAULT_TZ "EST5EDT,M3.2.0,M11.1.0"
#define NTP_SERVER_1 "pool.ntp.org"
#define NTP_SERVER_2 "time.nist.gov"

// ---------- Watchdog ----------
// Longest legitimate block is ~1 s (SCD41 stop + FRC); 15 s leaves a wide margin.
#define WDT_TIMEOUT_S 15

// ---------- Network ----------
#define DEFAULT_HOSTNAME "co2"  // -> co2.local

// ---------- Sensor defaults ----------
#define DEFAULT_TEMP_OFFSET_C 4.0f  // SCD4x factory default
#define DEFAULT_ALTITUDE_M 300
#define DEFAULT_ASC_ENABLED false  // the room never airs out to outdoor level: calibrate outdoors (FRC)
#define DEFAULT_ASC_TARGET_PPM 420

// ---------- Calibration (FRC) stability check ----------
// The SCD41 output is internally smoothed: in steady air the 5 s samples scatter by only
// 1..2 ppm std (measured). A room drifting by ~90 ppm in 5 min gave 28..32 ppm std, breath
// nearby gives more. 15 ppm over 5 min passes steady (also windy outdoor) air and rejects
// drift; 5 min also covers the response time of a reference meter (~1..2 min).
#define DEFAULT_CAL_WINDOW_MIN 5
#define DEFAULT_CAL_MAX_STD_PPM 15

// ---------- CO2 colour thresholds, ppm ----------
#define DEFAULT_CO2_GOOD 800
#define DEFAULT_CO2_FAIR 1000
#define DEFAULT_CO2_POOR 1500

// ---------- History ----------
#define DEFAULT_HISTORY_DAYS 14
