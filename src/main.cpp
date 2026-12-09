#include <Arduino.h>
#include <LittleFS.h>
#include <Wire.h>
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <time.h>

#include "app_settings.h"
#include "auth.h"
#include "board_io.h"
#include "calib.h"
#include "config.h"
#include "console.h"
#include "history.h"
#include "log.h"
#include "net.h"
#include "probe_settings.h"
#include "probes.h"
#include "scd41.h"
#include "secrets_select.h"
#include "sensor_settings.h"
#include "shared_state.h"
#include "sysinfo.h"
#include "version.h"
#include "web.h"

static const char *TAG = "main";

static Scd41 g_scd41;

static void logChipInfo() {
  esp_chip_info_t info;
  esp_chip_info(&info);

  uint32_t flashSize = 0;
  esp_flash_get_size(nullptr, &flashSize);

  LOGI(TAG, "chip %s rev %u, %u core(s), flash %lu MB, PSRAM %s", ESP.getChipModel(), (unsigned)ESP.getChipRevision(),
       (unsigned)info.cores, (unsigned long)(flashSize / (1024 * 1024)), psramFound() ? "yes" : "no");
  LOGI(TAG, "sketch %lu KB, free OTA slot %lu KB", (unsigned long)(ESP.getSketchSize() / 1024),
       (unsigned long)(ESP.getFreeSketchSpace() / 1024));
}

// Task watchdog: the loop task must come back within WDT_TIMEOUT_S, otherwise the
// chip reboots. The Arduino core feeds it after every loop() pass once enabled.
static void setupWatchdog() {
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms = WDT_TIMEOUT_S * 1000;
  cfg.idle_core_mask = (1 << 0);  // also watch the core-0 idle task (Wi-Fi / TCP side)
  cfg.trigger_panic = true;
  esp_task_wdt_reconfigure(&cfg);
  enableLoopWDT();
}

static void updateLeds() {
  using board_io::LedMode;

  LedMode sys = LedMode::Off;
  if (net::state() == net::State::Portal) sys = LedMode::FastBlink;
  else if (!net::connected()) sys = LedMode::SlowBlink;
  board_io::setLed(board_io::System, sys);

  // CO2 traffic light; thresholds are re-read once a second (they change from the web UI)
  static AppSettings app = shared::app();
  static uint32_t lastAppRead = 0;
  if (millis() - lastAppRead >= 1000) {
    lastAppRead = millis();
    app = shared::app();
  }
  LedMode green = LedMode::Off, yellow = LedMode::Off, red = LedMode::Off;
  const SensorStatus st = g_scd41.status();
  if (st == SensorStatus::Error || st == SensorStatus::Missing) {
    yellow = LedMode::FastBlink;
  } else if (!g_scd41.hasData() || g_scd41.last().warmup) {
    green = LedMode::SlowBlink;
  } else {
    const uint16_t co2 = g_scd41.last().co2Ppm;
    if (co2 < app.co2Good) green = LedMode::On;
    else if (co2 < app.co2Fair) yellow = LedMode::On;
    else if (co2 < app.co2Poor) red = LedMode::On;
    else red = LedMode::SlowBlink;
  }
  board_io::setLed(board_io::Co2Green, green);
  board_io::setLed(board_io::Co2Yellow, yellow);
  board_io::setLed(board_io::Co2Red, red);

  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    LedMode p = LedMode::Off;
    switch (probes::reading(i).status) {
      case ProbeStatus::Absent: p = LedMode::Off; break;
      case ProbeStatus::Starting:
      case ProbeStatus::Ok: p = LedMode::On; break;
      case ProbeStatus::Error: p = LedMode::FastBlink; break;
    }
    board_io::setLed(board_io::Probe0 + i, p);
  }
}

static bool mountFs() {
  // formatOnFail = true: a blank or corrupted partition is formatted on first boot.
  if (!LittleFS.begin(true)) {
    LOGE(TAG, "LittleFS mount failed");
    return false;
  }
  LOGI(TAG, "LittleFS mounted: %u KB used of %u KB", (unsigned)(LittleFS.usedBytes() / 1024),
       (unsigned)(LittleFS.totalBytes() / 1024));
  return true;
}

static void logHealth() {
  LOGI(TAG, "health: heap free %lu B (min %lu B, max block %lu B), fs free %u KB, uptime %lu s, wifi %s %d dBm",
       (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap(), (unsigned long)ESP.getMaxAllocHeap(),
       (unsigned)((LittleFS.totalBytes() - LittleFS.usedBytes()) / 1024), (unsigned long)(millis() / 1000),
       net::stateName(), net::rssi());
}

static void logNewReading() {
  static uint32_t lastSeq = 0;
  const Co2Reading &r = g_scd41.last();
  if (r.seq == lastSeq) return;
  lastSeq = r.seq;
  char probesStr[16 * MAX_PROBES + 1] = "";
  size_t n = 0;
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    const ProbeReading &p = probes::reading(i);
    if (p.hasValue) n += snprintf(probesStr + n, sizeof(probesStr) - n, ", P%u %.2f C", i + 1, p.tempC);
    else n += snprintf(probesStr + n, sizeof(probesStr) - n, ", P%u --", i + 1);
    if (n >= sizeof(probesStr)) break;
  }
  LOGI("meas", "CO2 %u ppm, T %.2f C, RH %.1f %%%s%s", r.co2Ppm, r.tempC, r.rhPct, probesStr,
       r.warmup ? " (warm-up)" : "");
}

// Feed every new sample into the minute accumulator (SCD41 warm-up samples excluded).
static void feedHistory() {
  static uint32_t lastCo2Seq = 0;
  static uint32_t lastProbeSeq[MAX_PROBES] = {};
  const Co2Reading &r = g_scd41.last();
  if (r.seq != lastCo2Seq) {
    lastCo2Seq = r.seq;
    if (!r.warmup) history::addAir(r.co2Ppm, r.tempC, r.rhPct);
  }
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    const ProbeReading &p = probes::reading(i);
    if (p.seq != lastProbeSeq[i]) {
      lastProbeSeq[i] = p.seq;
      if (p.hasValue) history::addProbe(i, p.tempC);
    }
  }
}

// Raw samples for the calibration stability check. A measurement restart (settings change,
// FRC, re-init) starts a new series: the old samples describe a different sensor state.
static void feedCalib() {
  static uint32_t lastSeq = 0;
  static uint32_t lastSince = 0;
  if (g_scd41.measuringSinceMs() != lastSince) {
    lastSince = g_scd41.measuringSinceMs();
    calib::clearSamples();
  }
  const Co2Reading &r = g_scd41.last();
  if (r.seq == lastSeq) return;
  lastSeq = r.seq;
  if (!r.warmup) calib::addSample(r.co2Ppm, r.atMs);
}

static void runPendingFrc() {
  FrcStatus r;
  if (!shared::takePendingFrc(r)) return;
  r.atMs = millis();
  if (g_scd41.forceRecalibration(r.targetPpm, r.correctionPpm)) {
    r.state = FrcStatus::Ok;
  } else {
    r.state = FrcStatus::Failed;
    strlcpy(r.error, g_scd41.lastError(), sizeof(r.error));
    LOGE(TAG, "FRC failed: %s", r.error);
  }
  shared::setFrcResult(r);

  calib::LogEntry e;
  e.ts = net::timeValid() ? (uint32_t)time(nullptr) : 0;
  e.targetPpm = r.targetPpm;
  e.beforePpm = r.beforePpm;
  e.correctionPpm = r.correctionPpm;
  e.ok = r.state == FrcStatus::Ok;
  if (!e.ok) strlcpy(e.error, r.error, sizeof(e.error));
  calib::appendLog(e);
}

// Planned restart: save the unsaved history first.
static void requestPortalSaved() {
  history::flush();
  net::requestPortal();
}

static void logStatusChange() {
  static SensorStatus prev = SensorStatus::Starting;
  const SensorStatus cur = g_scd41.status();
  if (cur == prev) return;
  LOGI(TAG, "SCD41 status: %s -> %s", sensorStatusName(prev), sensorStatusName(cur));
  prev = cur;
}

void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(200);  // give the USB-serial bridge a moment so the banner is not lost

  Serial.println();
  LOGI(TAG, "%s v%s (built %s %s)", FW_NAME, FW_VERSION, __DATE__, __TIME__);
  LOGI(TAG, "reset reason: %s", resetReasonName(esp_reset_reason()));
  logChipInfo();
  setupWatchdog();
  board_io::begin();
  if (SECRETS_FROM_EXAMPLE) {
    LOGW(TAG, "include/secrets.h not found, using example secrets - change them before deploying");
  }
  mountFs();
  history::begin();
  calib::begin();

  const AppSettings app = app_settings::load();
  const SensorSettings sensor = settings::loadSensor();
  shared::begin(app, sensor);
  ProbeSettings probeCfg[MAX_PROBES];
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    probeCfg[i] = probe_settings::load(i);
    shared::setProbeSettings(i, probeCfg[i]);
  }
  auth::begin();

  g_scd41.begin(Wire, I2C_SDA_PIN, I2C_SCL_PIN, I2C_FREQ_HZ, sensor);
  probes::begin(probeCfg, app.probeResolution);
  console::begin(g_scd41);
  net::begin(app.hostname, app.tz);
  LOGI(TAG, "type 'help' for console commands");
}

// Hand data to the web side and run what it asked for (slow actions stay in this task).
static void serviceShared() {
  static uint32_t lastPublish = 0;
  if (millis() - lastPublish >= 250) {
    lastPublish = millis();
    shared::publishLive(g_scd41);
  }
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    ProbeSettings ps;
    if (shared::takePendingProbeSettings(i, ps)) probes::applySettings(i, ps);
  }
  const uint32_t changed = probes::takeSettingsChangedMask();
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    if (changed & (1u << i)) shared::setProbeSettings(i, probes::settings(i));
  }
  if (shared::takePendingRescan()) probes::rescan();
  static uint32_t lastResCheck = 0;
  if (millis() - lastResCheck >= 1000) {
    lastResCheck = millis();
    probes::setResolution(shared::app().probeResolution);
  }

  SensorSettings s;
  if (shared::takePendingSensorSettings(s)) {
    LOGI(TAG, "applying new sensor settings");
    g_scd41.applySettings(s);
  }
  runPendingFrc();
  switch (shared::takePendingAction()) {
    case PendingAction::Reboot:
      LOGW(TAG, "reboot requested from web");
      history::flush();
      delay(100);
      ESP.restart();
      break;
    case PendingAction::Portal:
      requestPortalSaved();
      break;
    case PendingAction::HistoryReset:
      history::reset();
      break;
    case PendingAction::None:
      break;
  }
  // Main web server only in station mode (the portal owns port 80 otherwise).
  if (!web::started() && net::connected()) web::begin();
}

void loop() {
  net::loop();
  g_scd41.loop();
  probes::loop();
  feedHistory();
  feedCalib();
  history::loop();
  serviceShared();
  board_io::loop();
  if (board_io::longPressed()) requestPortalSaved();
  updateLeds();
  logStatusChange();
  logNewReading();
  console::loop();

  static uint32_t lastHealth = 0;
  if (millis() - lastHealth >= HEALTH_LOG_PERIOD_MS) {
    lastHealth = millis();
    logHealth();
  }
  delay(5);
}
