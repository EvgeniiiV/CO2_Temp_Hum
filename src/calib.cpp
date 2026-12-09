#include "calib.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string.h>

#include "history_core.h"
#include "log.h"

static const char *TAG = "calib";
static const char *LOG_PATH = "/calib.json";
static const char *LOG_TMP_PATH = "/calib.tmp";

static SemaphoreHandle_t g_mtx = nullptr;
static hist::Ring<calib::Sample, calib::SAMPLE_CAPACITY> g_samples;
static calib::LogEntry g_log[calib::LOG_CAPACITY];  // oldest first
static size_t g_logN = 0;

namespace {
struct Lock {
  Lock() { xSemaphoreTake(g_mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(g_mtx); }
};
}  // namespace

// File format: [{"ts":..,"target":..,"before":..,"correction":..}|{...,"error":".."}], oldest first.
static void loadLog() {
  File f = LittleFS.open(LOG_PATH, "r");
  if (!f) return;
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err || !doc.is<JsonArray>()) {
    LOGW(TAG, "%s unreadable (%s), starting a new log", LOG_PATH, err.c_str());
    return;
  }
  for (JsonObject o : doc.as<JsonArray>()) {
    calib::LogEntry e;
    e.ts = o["ts"] | 0UL;
    e.targetPpm = o["target"] | 0;
    e.beforePpm = o["before"] | 0;
    e.correctionPpm = o["correction"] | 0;
    e.ok = o["error"].isNull();
    if (!e.ok) strlcpy(e.error, o["error"] | "", sizeof(e.error));
    if (g_logN == calib::LOG_CAPACITY) {
      memmove(&g_log[0], &g_log[1], sizeof(g_log[0]) * (calib::LOG_CAPACITY - 1));
      g_logN--;
    }
    g_log[g_logN++] = e;
  }
  LOGI(TAG, "calibration log: %u entries", (unsigned)g_logN);
}

// Writes a temporary file first, so a power cut mid-write keeps the previous log.
static bool saveLogLocked() {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (size_t i = 0; i < g_logN; i++) {
    const calib::LogEntry &e = g_log[i];
    JsonObject o = arr.add<JsonObject>();
    o["ts"] = e.ts;
    o["target"] = e.targetPpm;
    o["before"] = e.beforePpm;
    if (e.ok) o["correction"] = e.correctionPpm;
    else o["error"] = (const char *)e.error;
  }
  File f = LittleFS.open(LOG_TMP_PATH, "w");
  if (!f) return false;
  const size_t want = measureJson(doc);
  const size_t wrote = serializeJson(doc, f);
  f.close();
  if (wrote != want) {
    LittleFS.remove(LOG_TMP_PATH);
    return false;
  }
  LittleFS.remove(LOG_PATH);
  return LittleFS.rename(LOG_TMP_PATH, LOG_PATH);
}

void calib::begin() {
  g_mtx = xSemaphoreCreateMutex();
  if (!LittleFS.exists(LOG_PATH) && LittleFS.exists(LOG_TMP_PATH)) LittleFS.rename(LOG_TMP_PATH, LOG_PATH);
  loadLog();
}

void calib::addSample(uint16_t co2, uint32_t atMs) {
  Lock l;
  g_samples.push(Sample{atMs, co2});
}

void calib::clearSamples() {
  Lock l;
  g_samples.clear();
}

void calib::appendLog(const LogEntry &e) {
  Lock l;
  if (g_logN == LOG_CAPACITY) {
    memmove(&g_log[0], &g_log[1], sizeof(g_log[0]) * (LOG_CAPACITY - 1));
    g_logN--;
  }
  g_log[g_logN++] = e;
  if (!saveLogLocked()) LOGE(TAG, "cannot write %s", LOG_PATH);
}

size_t calib::samples(Sample *out, size_t max) {
  Lock l;
  const size_t n = g_samples.size() < max ? g_samples.size() : max;
  const size_t skip = g_samples.size() - n;  // keep the newest
  for (size_t i = 0; i < n; i++) out[i] = g_samples[skip + i];
  return n;
}

calib::Stats calib::windowStats(uint32_t windowS) {
  uint16_t v[SAMPLE_CAPACITY];
  size_t n = 0;
  {
    Lock l;
    const uint32_t now = millis();
    for (size_t i = 0; i < g_samples.size(); i++) {
      if (now - g_samples[i].atMs <= windowS * 1000UL) v[n++] = g_samples[i].co2;
    }
  }
  return stats(v, n);
}

size_t calib::readLog(LogEntry *out, size_t max) {
  Lock l;
  size_t n = 0;
  for (size_t i = g_logN; i > 0 && n < max; i--) out[n++] = g_log[i - 1];
  return n;
}
