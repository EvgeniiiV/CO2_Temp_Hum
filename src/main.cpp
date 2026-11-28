#include <Arduino.h>
#include <LittleFS.h>
#include <Wire.h>
#include <esp_chip_info.h>
#include <esp_flash.h>

#include "config.h"
#include "console.h"
#include "log.h"
#include "scd41.h"
#include "secrets_select.h"
#include "sensor_settings.h"
#include "version.h"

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
  LOGI(TAG, "health: heap free %lu B (min %lu B, max block %lu B), fs free %u KB, uptime %lu s",
       (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap(), (unsigned long)ESP.getMaxAllocHeap(),
       (unsigned)((LittleFS.totalBytes() - LittleFS.usedBytes()) / 1024), (unsigned long)(millis() / 1000));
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
  logChipInfo();
  if (SECRETS_FROM_EXAMPLE) {
    LOGW(TAG, "include/secrets.h not found, using example secrets - change them before deploying");
  }
  mountFs();

  g_scd41.begin(Wire, I2C_SDA_PIN, I2C_SCL_PIN, I2C_FREQ_HZ, settings::loadSensor());
  console::begin(g_scd41);
  LOGI(TAG, "type 'help' for console commands");
}

void loop() {
  g_scd41.loop();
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
