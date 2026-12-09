#include "console.h"

#include <Arduino.h>

#include <WiFi.h>
#include <time.h>

#include "calib.h"
#include "history.h"
#include "log.h"
#include "net.h"
#include "probes.h"
#include "scd41.h"
#include "sensor_settings.h"
#include "shared_state.h"

static const char *TAG = "console";
static Scd41 *g_sensor = nullptr;
static char g_line[64];
static size_t g_len = 0;

static void printHelp() {
  Serial.println(F("commands:\n"
                   "  show             sensor status and settings\n"
                   "  offset <C>       temperature offset, 0..20\n"
                   "  alt <m>          altitude, 0..3000\n"
                   "  asc on|off       automatic self-calibration\n"
                   "  asctgt <ppm>     ASC baseline target, 380..500\n"
                   "  frc <ppm>        forced recalibration, 350..2000 (known air, >= 3 min)\n"
                   "  reinit          re-initialise the sensor\n"
                   "  probes           DS18B20 sockets: status, ROM, values\n"
                   "  rescan           re-detect DS18B20 probes\n"
                   "  net              Wi-Fi / time status\n"
                   "  portal           reboot into the Wi-Fi setup portal\n"
                   "  wdt              hang the loop to test the watchdog\n"
                   "  reboot           restart the ESP32"));
}

static void printProbes() {
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    const ProbeReading &r = probes::reading(i);
    const ProbeSettings &s = probes::settings(i);
    Serial.printf("socket %u GPIO%d '%s': %s, ROM %08lx%08lx%s, errors %lu", i + 1, PROBE_PINS[i], s.name,
                  probeStatusName(r.status), (unsigned long)(r.rom >> 32), (unsigned long)(r.rom & 0xFFFFFFFFUL),
                  r.multiple ? " (+more devices!)" : "", (unsigned long)r.errors);
    if (r.hasValue) Serial.printf(", %.2f C (raw %.4f, offset %+.2f)", r.tempC, r.rawC, s.offsetC);
    if (r.lastError[0]) Serial.printf(", last error '%s'", r.lastError);
    Serial.println();
  }
}

static void printShow() {
  const Co2Reading &r = g_sensor->last();
  const SensorSettings &s = g_sensor->settings();
  Serial.printf("status %s, errors %lu, last error '%s'\n", sensorStatusName(g_sensor->status()),
                (unsigned long)g_sensor->errorCount(), g_sensor->lastError());
  if (g_sensor->hasData()) {
    Serial.printf("last: CO2 %u ppm, T %.2f C, RH %.1f %% (%lu s ago)\n", r.co2Ppm, r.tempC, r.rhPct,
                  (unsigned long)((millis() - r.atMs) / 1000));
  }
  Serial.printf("settings: offset %.2f C, altitude %u m, ASC %s, ASC target %u ppm\n", s.tempOffsetC, s.altitudeM,
                s.ascEnabled ? "on" : "off", s.ascTargetPpm);
}

// Save to NVS; the loop applies it to the sensor (same path as the web UI).
static void commit(const SensorSettings &s) {
  if (!settings::saveSensor(s)) {
    Serial.println(F("NVS save failed"));
    return;
  }
  shared::queueSensorSettings(s);
  Serial.println(F("saved, applying"));
}

static void execute(char *line) {
  char *cmd = strtok(line, " \t");
  char *arg = strtok(nullptr, " \t");
  if (!cmd) return;

  SensorSettings s = shared::sensor();
  if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) {
    printHelp();
  } else if (!strcmp(cmd, "show")) {
    printShow();
  } else if (!strcmp(cmd, "offset") && arg) {
    const float v = atof(arg);
    if (!validTempOffset(v)) { Serial.println(F("offset must be 0..20 C")); return; }
    s.tempOffsetC = v;
    commit(s);
  } else if (!strcmp(cmd, "alt") && arg) {
    const long v = atol(arg);
    if (!validAltitude(v)) { Serial.println(F("altitude must be 0..3000 m")); return; }
    s.altitudeM = (uint16_t)v;
    commit(s);
  } else if (!strcmp(cmd, "asc") && arg && (!strcmp(arg, "on") || !strcmp(arg, "off"))) {
    s.ascEnabled = !strcmp(arg, "on");
    commit(s);
  } else if (!strcmp(cmd, "asctgt") && arg) {
    const long v = atol(arg);
    if (!validAscTarget(v)) { Serial.println(F("ASC target must be 380..500 ppm")); return; }
    s.ascTargetPpm = (uint16_t)v;
    commit(s);
  } else if (!strcmp(cmd, "frc") && arg) {
    const long v = atol(arg);
    if (!calib::validTarget(v)) { Serial.println(F("FRC target must be 350..2000 ppm")); return; }
    // The console skips the stability check (diagnostics); the web UI enforces it.
    const calib::Stats st = calib::windowStats(shared::app().calWindowMin * 60UL);
    if (!shared::queueFrc((uint16_t)v, st.n ? (uint16_t)lroundf(st.mean) : 0)) {
      Serial.println(F("a calibration is already pending"));
      return;
    }
    Serial.printf("FRC queued (mean %.0f ppm, std %.1f over %u samples), see log\n", st.mean, st.std, st.n);
  } else if (!strcmp(cmd, "reinit")) {
    g_sensor->requestReinit();
  } else if (!strcmp(cmd, "probes")) {
    printProbes();
  } else if (!strcmp(cmd, "rescan")) {
    shared::queueRescan();
  } else if (!strcmp(cmd, "net")) {
    Serial.printf("wifi %s, SSID '%s', IP %s, RSSI %d dBm, host %s.local\n", net::stateName(), WiFi.SSID().c_str(),
                  WiFi.localIP().toString().c_str(), net::rssi(), net::hostname());
    if (net::timeValid()) {
      const time_t t = time(nullptr);
      struct tm lt;
      localtime_r(&t, &lt);
      char buf[40];
      strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S %Z", &lt);
      Serial.printf("time %s\n", buf);
    } else {
      Serial.println(F("time not set yet"));
    }
  } else if (!strcmp(cmd, "portal")) {
    history::flush();
    net::requestPortal();
  } else if (!strcmp(cmd, "wdt")) {
    LOGW(TAG, "hanging the loop, watchdog should reset in ~%d s", WDT_TIMEOUT_S);
    for (;;) {
    }
  } else if (!strcmp(cmd, "reboot")) {
    LOGI(TAG, "rebooting");
    history::flush();
    Serial.flush();
    ESP.restart();
  } else {
    Serial.println(F("unknown command, type 'help'"));
  }
}

void console::begin(Scd41 &sensor) { g_sensor = &sensor; }

void console::loop() {
  while (Serial.available()) {
    const int c = Serial.read();
    if (c == '\r' || c == '\n') {
      if (g_len) {
        g_line[g_len] = '\0';
        g_len = 0;
        execute(g_line);
      }
    } else if (g_len < sizeof(g_line) - 1) {
      g_line[g_len++] = (char)c;
    }
  }
}
