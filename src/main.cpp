#include <Arduino.h>
#include <LittleFS.h>
#include <Wire.h>
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_system.h>
#include <esp_task_wdt.h>

#include "app_settings.h"
#include "auth.h"
#include "board_io.h"
#include "config.h"
#include "console.h"
#include "log.h"
#include "net.h"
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

static void updateLed() {
  using board_io::LedMode;
  LedMode m = LedMode::Off;
  if (net::state() == net::State::Portal) m = LedMode::FastBlink;
  else if (g_scd41.status() == SensorStatus::Error || g_scd41.status() == SensorStatus::Missing) m = LedMode::DoubleFlash;
  else if (!net::connected()) m = LedMode::SlowBlink;
  board_io::setLed(m);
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
  LOGI("meas", "CO2 %u ppm, T %.2f C, RH %.1f %%%s", r.co2Ppm, r.tempC, r.rhPct, r.warmup ? " (warm-up)" : "");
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

  const AppSettings app = app_settings::load();
  const SensorSettings sensor = settings::loadSensor();
  shared::begin(app, sensor);
  auth::begin();

  g_scd41.begin(Wire, I2C_SDA_PIN, I2C_SCL_PIN, I2C_FREQ_HZ, sensor);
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
  SensorSettings s;
  if (shared::takePendingSensorSettings(s)) {
    LOGI(TAG, "applying new sensor settings");
    g_scd41.applySettings(s);
  }
  uint16_t frcTarget = 0;
  if (shared::takePendingFrc(frcTarget)) {
    FrcStatus r;
    r.targetPpm = frcTarget;
    r.atMs = millis();
    if (g_scd41.forceRecalibration(frcTarget, r.correctionPpm)) {
      r.state = FrcStatus::Ok;
    } else {
      r.state = FrcStatus::Failed;
      strlcpy(r.error, g_scd41.lastError(), sizeof(r.error));
      LOGE(TAG, "FRC failed: %s", r.error);
    }
    shared::setFrcResult(r);
  }
  switch (shared::takePendingAction()) {
    case PendingAction::Reboot:
      LOGW(TAG, "reboot requested from web");
      delay(100);
      ESP.restart();
      break;
    case PendingAction::Portal:
      net::requestPortal();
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
  serviceShared();
  board_io::loop();
  if (board_io::longPressed()) net::requestPortal();
  updateLed();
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
