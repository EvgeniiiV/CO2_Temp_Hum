#include "web.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <AsyncJson.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <math.h>
#include <time.h>

#include "auth.h"
#include "log.h"
#include "ds18b20_parse.h"
#include "net.h"
#include "probe_settings.h"
#include "probes.h"
#include "shared_state.h"
#include "sysinfo.h"
#include "version.h"
#include "web_assets.h"

static const char *TAG = "web";
static AsyncWebServer *g_server = nullptr;

static constexpr const char *JSON_MIME = "application/json";

// ------------------------------------------------------------------ helpers

static bool allowRead(AsyncWebServerRequest *req) {
  if (shared::app().readPublic) return true;
  return auth::require(req);
}

static void sendJson(AsyncWebServerRequest *req, int code, const JsonDocument &doc) {
  String out;
  serializeJson(doc, out);
  AsyncWebServerResponse *res = req->beginResponse(code, JSON_MIME, out);
  res->addHeader("Cache-Control", "no-store");
  req->send(res);
}

static void sendError(AsyncWebServerRequest *req, int code, const char *msg) {
  JsonDocument doc;
  doc["error"] = msg;
  sendJson(req, code, doc);
}

static float round2(float v) { return roundf(v * 100.0f) / 100.0f; }

// Unix time of an event that happened at millis() == atMs, or 0 if the clock isn't set.
static time_t epochAt(uint32_t atMs) {
  if (!net::timeValid()) return 0;
  return time(nullptr) - (time_t)((millis() - atMs) / 1000);
}

// ------------------------------------------------------------------ static files

static void serveAsset(AsyncWebServerRequest *req, const WebAsset &a) {
  if (!allowRead(req)) return;
  const AsyncWebHeader *inm = req->getHeader("If-None-Match");
  if (inm && inm->value() == a.etag) {
    req->send(304);
    return;
  }
  AsyncWebServerResponse *res = req->beginResponse(200, a.mime, a.gz, a.gzLen);
  res->addHeader("Content-Encoding", "gzip");
  res->addHeader("ETag", a.etag);
  res->addHeader("Cache-Control", "no-cache");  // always revalidate: UI changes with firmware
  req->send(res);
}

// ------------------------------------------------------------------ probes

static const char *alarmName(ProbeAlarm a) {
  switch (a) {
    case ProbeAlarm::Low: return "low";
    case ProbeAlarm::High: return "high";
    case ProbeAlarm::None: break;
  }
  return "none";
}

// full = settings and diagnostics too (GET /api/probes), otherwise what the "now" tab needs.
static void fillProbe(JsonObject o, uint8_t idx, const ProbeReading &r, const ProbeSettings &ps, bool full) {
  o["id"] = idx + 1;
  o["name"] = String(ps.name);
  o["status"] = probeStatusName(r.status);
  if (r.hasValue) {
    o["temp"] = round2(r.tempC);
    o["age_s"] = (millis() - r.atMs) / 1000;
  }
  o["alarm"] = alarmName(r.alarm);
  if (r.lastError[0] && r.status != ProbeStatus::Ok) o["error"] = String(r.lastError);
  if (!full) return;
  o["pin"] = PROBE_PINS[idx];
  if (r.hasValue) o["raw"] = round2(r.rawC);
  char rom[20] = "";
  if (r.rom) {
    snprintf(rom, sizeof(rom), "%08lx%08lx", (unsigned long)(r.rom >> 32), (unsigned long)(r.rom & 0xFFFFFFFFUL));
  }
  o["rom"] = String(rom);
  o["multiple"] = r.multiple;
  o["errors"] = r.errors;
  o["offset"] = round2(ps.offsetC);
  o["alarm_lo_on"] = ps.alarmLoEnabled;
  o["alarm_lo"] = round2(ps.alarmLo);
  o["alarm_hi_on"] = ps.alarmHiEnabled;
  o["alarm_hi"] = round2(ps.alarmHi);
}

static void handleGetProbes(AsyncWebServerRequest *req) {
  if (!allowRead(req)) return;
  const LiveSnapshot s = shared::live();
  JsonDocument doc;
  doc["resolution"] = shared::app().probeResolution;
  JsonArray arr = doc["probes"].to<JsonArray>();
  for (uint8_t i = 0; i < MAX_PROBES; i++) fillProbe(arr.add<JsonObject>(), i, s.probes[i], shared::probeSettings(i), true);
  sendJson(req, 200, doc);
}

static void handleRescan(AsyncWebServerRequest *req) {
  if (!auth::require(req)) return;
  shared::queueRescan();
  JsonDocument doc;
  doc["ok"] = true;
  sendJson(req, 200, doc);
}

// POST /api/probes/<n>: partial update of name, offset, alarm_lo_on, alarm_lo, alarm_hi_on, alarm_hi.
static void handlePostProbe(AsyncWebServerRequest *req, JsonVariant &body, uint8_t idx) {
  if (!auth::require(req)) return;
  if (!body.is<JsonObject>()) return sendError(req, 400, "ожидается JSON-объект");
  JsonObject in = body.as<JsonObject>();
  ProbeSettings ps = shared::probeSettings(idx);

  if (!in["name"].isNull()) {
    String n = in["name"].as<String>();
    n.trim();
    if (!validProbeName(n.c_str())) return sendError(req, 400, "имя щупа: от 1 до ~20 символов");
    strlcpy(ps.name, n.c_str(), sizeof(ps.name));
  }
  if (!in["offset"].isNull()) {
    if (!in["offset"].is<float>()) return sendError(req, 400, "поправка: число");
    const float v = in["offset"].as<float>();
    if (!validProbeOffset(v)) return sendError(req, 400, "поправка щупа: −10..+10 °C");
    ps.offsetC = v;
  }
  const char *boolKeys[] = {"alarm_lo_on", "alarm_hi_on"};
  bool *boolDst[] = {&ps.alarmLoEnabled, &ps.alarmHiEnabled};
  const char *numKeys[] = {"alarm_lo", "alarm_hi"};
  float *numDst[] = {&ps.alarmLo, &ps.alarmHi};
  for (uint8_t k = 0; k < 2; k++) {
    if (!in[boolKeys[k]].isNull()) {
      if (!in[boolKeys[k]].is<bool>()) return sendError(req, 400, "включение порога: true/false");
      *boolDst[k] = in[boolKeys[k]].as<bool>();
    }
    if (!in[numKeys[k]].isNull()) {
      if (!in[numKeys[k]].is<float>()) return sendError(req, 400, "порог: число");
      *numDst[k] = in[numKeys[k]].as<float>();
    }
  }
  if (!validProbeAlarms(ps.alarmLoEnabled, ps.alarmLo, ps.alarmHiEnabled, ps.alarmHi)) {
    return sendError(req, 400, "пороги: −55..+125 °C, нижний меньше верхнего");
  }
  shared::queueProbeSettings(idx, ps);  // saved to NVS and applied by the loop
  LOGI(TAG, "probe %u settings updated", idx + 1);

  JsonDocument doc;
  doc["ok"] = true;
  fillProbe(doc["probe"].to<JsonObject>(), idx, shared::live().probes[idx], ps, true);
  sendJson(req, 200, doc);
}

// ------------------------------------------------------------------ API: read

static void handleNow(AsyncWebServerRequest *req) {
  if (!allowRead(req)) return;
  const LiveSnapshot s = shared::live();
  const AppSettings app = shared::app();

  JsonDocument doc;
  doc["time"] = net::timeValid() ? (long long)time(nullptr) : 0;
  doc["sensor"] = sensorStatusName(s.status);
  if (s.lastError[0]) doc["sensor_error"] = s.lastError;
  if (s.hasData) {
    doc["co2"] = s.reading.co2Ppm;
    doc["temp"] = round2(s.reading.tempC);
    doc["rh"] = round2(s.reading.rhPct);
    doc["age_s"] = (millis() - s.reading.atMs) / 1000;
    doc["ts"] = (long long)epochAt(s.reading.atMs);
    doc["warmup"] = s.reading.warmup;
  }
  JsonObject lv = doc["co2_levels"].to<JsonObject>();
  lv["good"] = app.co2Good;
  lv["fair"] = app.co2Fair;
  lv["poor"] = app.co2Poor;
  JsonArray pr = doc["probes"].to<JsonArray>();
  for (uint8_t i = 0; i < MAX_PROBES; i++) fillProbe(pr.add<JsonObject>(), i, s.probes[i], shared::probeSettings(i), false);
  sendJson(req, 200, doc);
}

static void handleStatus(AsyncWebServerRequest *req) {
  if (!allowRead(req)) return;
  const LiveSnapshot s = shared::live();

  JsonDocument doc;
  doc["fw"] = FW_VERSION;
  doc["build"] = __DATE__ " " __TIME__;
  doc["uptime_s"] = millis() / 1000;
  doc["reset_reason"] = resetReasonName(esp_reset_reason());
  doc["heap_free"] = ESP.getFreeHeap();
  doc["heap_min"] = ESP.getMinFreeHeap();
  doc["heap_max_block"] = ESP.getMaxAllocHeap();
  doc["fs_total"] = LittleFS.totalBytes();
  doc["fs_used"] = LittleFS.usedBytes();
  doc["hostname"] = net::hostname();
  doc["time_valid"] = net::timeValid();
  doc["time"] = net::timeValid() ? (long long)time(nullptr) : 0;

  JsonObject w = doc["wifi"].to<JsonObject>();
  w["state"] = net::stateName();
  w["ssid"] = WiFi.SSID();
  w["ip"] = WiFi.localIP().toString();
  w["rssi"] = net::rssi();
  w["mac"] = WiFi.macAddress();

  JsonObject sn = doc["sensor"].to<JsonObject>();
  sn["status"] = sensorStatusName(s.status);
  char serial[16];
  snprintf(serial, sizeof(serial), "%04x%08lx", (unsigned)(s.serial >> 32), (unsigned long)(s.serial & 0xFFFFFFFFUL));
  sn["serial"] = serial;
  sn["errors"] = s.errorCount;
  sn["last_error"] = s.lastError;
  sn["measuring_s"] = s.measuringSinceMs ? (millis() - s.measuringSinceMs) / 1000 : 0;

  const FrcStatus f = shared::frc();
  if (f.state != FrcStatus::None) {
    static const char *const FRC_STATE[] = {"none", "pending", "ok", "failed"};
    JsonObject fo = doc["frc"].to<JsonObject>();
    fo["state"] = FRC_STATE[f.state];
    fo["target"] = f.targetPpm;
    if (f.state == FrcStatus::Ok) fo["correction"] = f.correctionPpm;
    if (f.state == FrcStatus::Failed) fo["error"] = String(f.error);
    if (f.atMs) fo["ago_s"] = (millis() - f.atMs) / 1000;
  }
  sendJson(req, 200, doc);
}

static void fillSettings(JsonObject doc) {
  const AppSettings a = shared::app();
  const SensorSettings s = shared::sensor();
  JsonObject c = doc["co2"].to<JsonObject>();
  c["good"] = a.co2Good;
  c["fair"] = a.co2Fair;
  c["poor"] = a.co2Poor;
  doc["temp_offset"] = round2(s.tempOffsetC);
  doc["altitude"] = s.altitudeM;
  doc["asc"] = s.ascEnabled;
  doc["asc_target"] = s.ascTargetPpm;
  // String(): ArduinoJson keeps const char* by pointer, and `a` dies when we return
  doc["hostname"] = String(a.hostname);
  doc["tz"] = String(a.tz);
  doc["read_public"] = a.readPublic;
  doc["history_days"] = a.historyDays;
  doc["probe_resolution"] = a.probeResolution;
}

static void handleGetSettings(AsyncWebServerRequest *req) {
  if (!allowRead(req)) return;
  JsonDocument doc;
  fillSettings(doc.to<JsonObject>());
  sendJson(req, 200, doc);
}

// ------------------------------------------------------------------ API: write

// Partial update: only keys present in the body are validated and changed.
static void handlePostSettings(AsyncWebServerRequest *req, JsonVariant &body) {
  if (!auth::require(req)) return;
  if (!body.is<JsonObject>()) return sendError(req, 400, "ожидается JSON-объект");
  JsonObject in = body.as<JsonObject>();

  AppSettings a = shared::app();
  SensorSettings s = shared::sensor();
  const AppSettings oldA = a;
  const SensorSettings oldS = s;

  if (in["co2"].is<JsonObject>()) {
    JsonObject c = in["co2"];
    const int32_t g = c["good"] | (int32_t)a.co2Good;
    const int32_t f = c["fair"] | (int32_t)a.co2Fair;
    const int32_t p = c["poor"] | (int32_t)a.co2Poor;
    if (!validCo2Thresholds(g, f, p)) return sendError(req, 400, "пороги CO2: 400..5000 ppm, по возрастанию");
    a.co2Good = g;
    a.co2Fair = f;
    a.co2Poor = p;
  }
  if (!in["temp_offset"].isNull()) {
    if (!in["temp_offset"].is<float>()) return sendError(req, 400, "температурная поправка: число");
    const float v = in["temp_offset"].as<float>();
    if (!validTempOffset(v)) return sendError(req, 400, "температурная поправка: 0..20 °C");
    s.tempOffsetC = v;
  }
  if (!in["altitude"].isNull()) {
    if (!in["altitude"].is<int>()) return sendError(req, 400, "высота: целое число");
    const int32_t v = in["altitude"].as<int>();
    if (!validAltitude(v)) return sendError(req, 400, "высота: 0..3000 м");
    s.altitudeM = v;
  }
  if (!in["asc"].isNull()) {
    if (!in["asc"].is<bool>()) return sendError(req, 400, "ASC: true/false");
    s.ascEnabled = in["asc"].as<bool>();
  }
  if (!in["asc_target"].isNull()) {
    if (!in["asc_target"].is<int>()) return sendError(req, 400, "цель ASC: целое число");
    const int32_t v = in["asc_target"].as<int>();
    if (!validAscTarget(v)) return sendError(req, 400, "цель ASC: 380..500 ppm");
    s.ascTargetPpm = v;
  }
  if (!in["hostname"].isNull()) {
    const char *v = in["hostname"].as<const char *>();
    if (!validHostname(v)) return sendError(req, 400, "имя хоста: 1..32 символа a-z, 0-9, дефис");
    strlcpy(a.hostname, v, sizeof(a.hostname));
  }
  if (!in["tz"].isNull()) {
    const char *v = in["tz"].as<const char *>();
    if (!validTz(v)) return sendError(req, 400, "часовой пояс: строка POSIX TZ без пробелов");
    strlcpy(a.tz, v, sizeof(a.tz));
  }
  if (!in["read_public"].isNull()) {
    if (!in["read_public"].is<bool>()) return sendError(req, 400, "read_public: true/false");
    a.readPublic = in["read_public"].as<bool>();
  }
  if (!in["history_days"].isNull()) {
    if (!in["history_days"].is<int>()) return sendError(req, 400, "срок хранения: целое число");
    const int32_t v = in["history_days"].as<int>();
    if (!validHistoryDays(v)) return sendError(req, 400, "срок хранения: 1..30 суток");
    a.historyDays = v;
  }

  if (!in["probe_resolution"].isNull()) {
    if (!in["probe_resolution"].is<int>()) return sendError(req, 400, "разрешение щупов: целое число");
    const int32_t v = in["probe_resolution"].as<int>();
    if (!ds18b20::validResolution(v)) return sendError(req, 400, "разрешение щупов: 9..12 бит");
    a.probeResolution = v;
  }

  const bool sensorChanged = !(s == oldS);
  const bool appChanged = !(a == oldA);
  if (sensorChanged) {
    if (!settings::saveSensor(s)) return sendError(req, 500, "ошибка записи NVS");
    shared::queueSensorSettings(s);  // applied by the loop (~0.5 s sensor stop/start)
  }
  if (appChanged) {
    if (!app_settings::save(a)) return sendError(req, 500, "ошибка записи NVS");
    shared::setApp(a);
  }
  const bool rebootRequired = strcmp(a.hostname, oldA.hostname) != 0 || strcmp(a.tz, oldA.tz) != 0;
  LOGI(TAG, "settings saved (sensor %s, app %s%s)", sensorChanged ? "changed" : "same", appChanged ? "changed" : "same",
       rebootRequired ? ", reboot required" : "");

  JsonDocument doc;
  doc["ok"] = true;
  doc["reboot_required"] = rebootRequired;
  fillSettings(doc["settings"].to<JsonObject>());
  sendJson(req, 200, doc);
}

static void handlePassword(AsyncWebServerRequest *req, JsonVariant &body) {
  if (!auth::require(req)) return;
  const char *p = body["new"].as<const char *>();
  if (!validWebPassword(p)) return sendError(req, 400, "пароль: 8..64 печатных символа ASCII");
  if (!auth::setPassword(p)) return sendError(req, 500, "ошибка записи NVS");
  JsonDocument doc;
  doc["ok"] = true;
  sendJson(req, 200, doc);
}

static constexpr uint16_t FRC_TARGET_MIN = 380;
static constexpr uint16_t FRC_TARGET_MAX = 2000;

// Forced recalibration: body {"target": ppm}. Executed by the loop; poll /api/status "frc".
static void handleFrc(AsyncWebServerRequest *req, JsonVariant &body) {
  if (!auth::require(req)) return;
  if (!body["target"].is<int>()) return sendError(req, 400, "укажите target, ppm");
  const int t = body["target"].as<int>();
  if (t < FRC_TARGET_MIN || t > FRC_TARGET_MAX) return sendError(req, 400, "target: 380..2000 ppm");
  const LiveSnapshot s = shared::live();
  const uint32_t runMs = s.measuringSinceMs ? millis() - s.measuringSinceMs : 0;
  if (s.status != SensorStatus::Ok || runMs < Scd41::FRC_MIN_RUN_MS) {
    char msg[160];
    snprintf(msg, sizeof(msg), "датчик должен непрерывно измерять не меньше 3 минут (сейчас %lu с)",
             (unsigned long)(runMs / 1000));
    return sendError(req, 409, msg);
  }
  shared::queueFrc((uint16_t)t);
  LOGW(TAG, "FRC to %d ppm requested", t);
  JsonDocument doc;
  doc["ok"] = true;
  sendJson(req, 202, doc);
}

static void handleAction(AsyncWebServerRequest *req, PendingAction a) {
  if (!auth::require(req)) return;
  shared::queueAction(a, 1000);  // let the response reach the browser first
  JsonDocument doc;
  doc["ok"] = true;
  sendJson(req, 200, doc);
}

// ------------------------------------------------------------------ setup

void web::begin() {
  if (g_server) return;
  g_server = new AsyncWebServer(80);

  for (size_t i = 0; i < WEB_ASSETS_COUNT; i++) {
    const WebAsset *a = &WEB_ASSETS[i];
    g_server->on(a->path, HTTP_GET, [a](AsyncWebServerRequest *req) { serveAsset(req, *a); });
    if (strcmp(a->path, "/index.html") == 0) {
      g_server->on("/", HTTP_GET, [a](AsyncWebServerRequest *req) { serveAsset(req, *a); });
    }
  }

  g_server->on("/api/now", HTTP_GET, handleNow);
  g_server->on("/api/status", HTTP_GET, handleStatus);
  g_server->on("/api/settings", HTTP_GET, handleGetSettings);

  auto *settingsPost = new AsyncCallbackJsonWebHandler("/api/settings", handlePostSettings);
  settingsPost->setMethod(HTTP_POST);
  settingsPost->setMaxContentLength(1024);
  g_server->addHandler(settingsPost);

  auto *pwPost = new AsyncCallbackJsonWebHandler("/api/password", handlePassword);
  pwPost->setMethod(HTTP_POST);
  pwPost->setMaxContentLength(256);
  g_server->addHandler(pwPost);

  auto *frcPost = new AsyncCallbackJsonWebHandler("/api/calibrate/frc", handleFrc);
  frcPost->setMethod(HTTP_POST);
  frcPost->setMaxContentLength(128);
  g_server->addHandler(frcPost);

  g_server->on("/api/probes", HTTP_GET, handleGetProbes);
  g_server->on("/api/probes/rescan", HTTP_POST, handleRescan);
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    static char paths[MAX_PROBES][20];
    snprintf(paths[i], sizeof(paths[i]), "/api/probes/%u", (unsigned)(i + 1));
    auto *h = new AsyncCallbackJsonWebHandler(paths[i], [i](AsyncWebServerRequest *r, JsonVariant &b) { handlePostProbe(r, b, i); });
    h->setMethod(HTTP_POST);
    h->setMaxContentLength(512);
    g_server->addHandler(h);
  }

  g_server->on("/api/reboot", HTTP_POST, [](AsyncWebServerRequest *r) { handleAction(r, PendingAction::Reboot); });
  g_server->on("/api/wifi/portal", HTTP_POST, [](AsyncWebServerRequest *r) { handleAction(r, PendingAction::Portal); });

  g_server->onNotFound([](AsyncWebServerRequest *req) {
    if (req->url().startsWith("/api/")) return sendError(req, 404, "нет такого API");
    req->redirect("/");
  });

  g_server->begin();
  LOGI(TAG, "web server started, %u embedded files", (unsigned)WEB_ASSETS_COUNT);
}

bool web::started() { return g_server != nullptr; }
