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

// ---------- 1-Wire (DS18B20 probes) ----------
// Do not use strapping pins (0, 2, 12, 15) or input-only pins (34-39).
#define ONEWIRE_PIN 4
#define MAX_PROBES 2

// ---------- Buttons / LED ----------
#define BUTTON_PIN 0   // BOOT button, active low, read only after boot
#define LED_PIN 2      // on-board LED of most ESP32 DevKit boards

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
#define DEFAULT_ASC_ENABLED true
#define DEFAULT_ASC_TARGET_PPM 420

// ---------- CO2 colour thresholds, ppm ----------
#define DEFAULT_CO2_GOOD 800
#define DEFAULT_CO2_FAIR 1000
#define DEFAULT_CO2_POOR 1500

// ---------- History ----------
#define DEFAULT_HISTORY_DAYS 14
