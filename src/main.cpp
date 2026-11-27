#include <Arduino.h>
#include <LittleFS.h>
#include <esp_chip_info.h>
#include <esp_flash.h>

#include "config.h"
#include "log.h"
#include "secrets_select.h"
#include "version.h"

static const char *TAG = "main";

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
  LOGI(TAG, "health: heap free %lu B (min %lu B, max block %lu B), fs free %u KB",
       (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap(), (unsigned long)ESP.getMaxAllocHeap(),
       (unsigned)((LittleFS.totalBytes() - LittleFS.usedBytes()) / 1024));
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
}

void loop() {
  static uint32_t lastHealth = 0;
  if (millis() - lastHealth >= HEALTH_LOG_PERIOD_MS) {
    lastHealth = millis();
    logHealth();
  }
  delay(10);
}
