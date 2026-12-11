#include "web.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <AsyncJson.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <math.h>

#include <memory>
#include <time.h>

#include "auth.h"
#include "calib.h"
#include "log.h"
#include "ds18b20_parse.h"
#include "history.h"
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
    // the offset is stored for the probe itself (by ROM code), so one must be plugged in
    if (v != ps.offsetC && shared::live().probes[idx].rom == 0) {
      return sendError(req, 409, "поправку можно задать только подключённому щупу");
    }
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

// ------------------------------------------------------------------ history

static constexpr uint32_t HISTORY_RANGE_MIN = 600;
static constexpr uint32_t HISTORY_RANGE_MAX = 31UL * 86400UL;
static constexpr size_t READ_BATCH = 64;

static uint32_t paramU32(AsyncWebServerRequest *req, const char *name, uint32_t def) {
  if (!req->hasParam(name)) return def;
  const long v = req->getParam(name)->value().toInt();
  return v > 0 ? (uint32_t)v : 0;
}

struct PointSink {
  hist::Point *pts;
  size_t n, cap;
};

static void collectPoint(void *ctx, const hist::Point &p) {
  PointSink *s = (PointSink *)ctx;
  if (s->n < s->cap) s->pts[s->n++] = p;
}

// Print into a fixed heap buffer (never grows). Excess output is dropped and flagged.
class BufPrint : public Print {
 public:
  BufPrint(char *buf, size_t cap) : buf_(buf), cap_(buf ? cap : 0) {}
  ~BufPrint() { free(buf_); }
  bool ok() const { return buf_ != nullptr; }
  bool overflow() const { return overflow_; }
  size_t length() const { return len_; }
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *data, size_t n) override {
    if (len_ + n > cap_) {
      overflow_ = true;
      n = cap_ - len_;
    }
    memcpy(buf_ + len_, data, n);
    len_ += n;
    return n;
  }
  // Hand the buffer over (the caller frees it).
  char *release() {
    char *b = buf_;
    buf_ = nullptr;
    return b;
  }

 private:
  char *buf_;
  size_t cap_;
  size_t len_ = 0;
  bool overflow_ = false;
};

// Send a finished buffer without copying it; it is freed when the response is done.
static void sendBuffer(AsyncWebServerRequest *req, const char *mime, BufPrint &out) {
  const size_t len = out.length();
  std::shared_ptr<char> data(out.release(), free);
  AsyncWebServerResponse *res = req->beginResponse(mime, len, [data, len](uint8_t *dst, size_t maxLen, size_t index) -> size_t {
    const size_t c = len - index < maxLen ? len - index : maxLen;
    memcpy(dst, data.get() + index, c);
    return c;
  });
  res->addHeader("Cache-Control", "no-store");
  req->send(res);
}

static void printNum(Print &o, float v, uint8_t decimals) {
  if (isnan(v)) o.print("null");
  else o.print(v, decimals);
}

static void printProbeNames(Print &o) {
  JsonDocument d;
  JsonArray a = d.to<JsonArray>();
  for (uint8_t i = 0; i < MAX_PROBES; i++) a.add(String(shared::probeSettings(i).name));
  serializeJson(d, o);
}

// GET /api/history?range=<s>&points=<n>: decimated, column-wise (uPlot format), null = no data.
static void handleHistory(AsyncWebServerRequest *req) {
  if (!allowRead(req)) return;
  const uint32_t range = paramU32(req, "range", 86400);
  uint32_t points = paramU32(req, "points", 600);
  if (range < HISTORY_RANGE_MIN || range > HISTORY_RANGE_MAX) return sendError(req, 400, "range: 600..2678400 с");
  if (points < 10) points = 10;
  if (points > 1000) points = 1000;
  if (!history::info().timeValid) {
    JsonDocument doc;
    doc["time_valid"] = false;
    return sendJson(req, 200, doc);
  }

  const uint32_t to = (uint32_t)time(nullptr);
  const uint32_t step = hist::stepFor(range, points);
  const uint32_t from = hist::alignedFrom(to, range, step);  // fixed bucket grid between refreshes
  PointSink sink = {(hist::Point *)malloc((points + 2) * sizeof(hist::Point)), 0, points + 2};
  hist::Record *buf = (hist::Record *)malloc(READ_BATCH * sizeof(hist::Record));
  if (!sink.pts || !buf) {
    free(sink.pts);
    free(buf);
    return sendError(req, 503, "мало памяти, повторите позже");
  }
  hist::Decimator dec(from, to, step, collectPoint, &sink);
  for (uint32_t after = from;;) {
    const size_t got = history::read(after, to, buf, READ_BATCH);
    if (!got) break;
    for (size_t i = 0; i < got; i++) dec.add(buf[i]);
    after = buf[got - 1].ts;
  }
  dec.finish();
  free(buf);

  // One allocation of an upper bound of the size: growing a response stream piece by piece
  // fragments the heap and, at ~30 KB, failed and hung the server (watchdog reboot).
  const size_t n = sink.n;
  const size_t perPoint = 11 + 6 + 8 + 6 + 8 * MAX_PROBES;  // ",<ts>" ",<co2>" ",<t>" ",<rh>" ",<probe>"
  const size_t cap = n * perPoint + 256 + MAX_PROBES * (2 * PROBE_NAME_MAX + 8);
  BufPrint out((char *)malloc(cap), cap);
  if (!out.ok()) {
    free(sink.pts);
    return sendError(req, 503, "мало памяти, повторите позже");
  }
  const hist::Point *p = sink.pts;
  out.printf("{\"time_valid\":true,\"from\":%lu,\"to\":%lu,\"step\":%lu,\"names\":", (unsigned long)from,
             (unsigned long)to, (unsigned long)dec.step());
  printProbeNames(out);
  out.print(",\"t\":[");
  for (size_t i = 0; i < n; i++) out.printf(i ? ",%lu" : "%lu", (unsigned long)p[i].ts);
  out.print("],\"co2\":[");
  for (size_t i = 0; i < n; i++) { if (i) out.print(','); printNum(out, p[i].co2, 0); }
  out.print("],\"temp\":[");
  for (size_t i = 0; i < n; i++) { if (i) out.print(','); printNum(out, p[i].temp, 2); }
  out.print("],\"rh\":[");
  for (size_t i = 0; i < n; i++) { if (i) out.print(','); printNum(out, p[i].rh, 1); }
  out.print("],\"p\":[");
  for (uint8_t k = 0; k < MAX_PROBES; k++) {
    out.print(k ? ",[" : "[");
    for (size_t i = 0; i < n; i++) { if (i) out.print(','); printNum(out, p[i].probe[k], 2); }
    out.print(']');
  }
  out.print("]}");
  free(sink.pts);
  if (out.overflow()) {
    LOGE(TAG, "history response exceeded %u B", (unsigned)cap);
    return sendError(req, 500, "ошибка формирования ответа");
  }
  sendBuffer(req, JSON_MIME, out);
}

// CSV for spreadsheet programs with Russian locale: ';' separator, decimal comma, UTF-8 BOM.
struct CsvState {
  uint32_t after = 0, to = 0;
  bool headerDone = false;
  bool done = false;
  char line[256];           // header: 2 probe names of up to 47 bytes fit
  size_t len = 0, off = 0;  // unsent part of `line`
  hist::Record batch[16];
  size_t bi = 0, bn = 0;    // next / count in `batch`
};

static size_t csvNum(char *out, size_t cap, float v, uint8_t decimals) {
  if (isnan(v)) return 0;
  const int n = snprintf(out, cap, "%.*f", decimals, v);
  if (n <= 0 || (size_t)n >= cap) return 0;
  for (int i = 0; i < n; i++) {
    if (out[i] == '.') out[i] = ',';
  }
  return (size_t)n;
}

static void csvRecordLine(CsvState &s, const hist::Record &r) {
  char *o = s.line;
  const size_t cap = sizeof(s.line);
  size_t n = 0;
  const time_t t = r.ts;
  struct tm lt;
  localtime_r(&t, &lt);
  n += strftime(o + n, cap - n, "%Y-%m-%d %H:%M", &lt);
  n += snprintf(o + n, cap - n, ";%lu;", (unsigned long)r.ts);
  if (r.co2 != hist::NO_CO2) n += snprintf(o + n, cap - n, "%u", r.co2);
  o[n++] = ';';
  n += csvNum(o + n, cap - n, hist::x100ToF(r.tempX100), 2);
  o[n++] = ';';
  n += csvNum(o + n, cap - n, r.rhX100 == hist::NO_U16 ? NAN : r.rhX100 / 100.0f, 1);
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    o[n++] = ';';
    n += csvNum(o + n, cap - n, hist::x100ToF(r.probeX100[i]), 2);
  }
  o[n++] = '\r';
  o[n++] = '\n';
  s.len = n;
  s.off = 0;
}

static void csvHeaderLine(CsvState &s) {
  String h = "\xEF\xBB\xBF";  // UTF-8 BOM: Excel then reads the Cyrillic headers correctly
  h += "Время;Unix;CO2, ppm;Температура, °C;Влажность, %";
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    String name = shared::probeSettings(i).name;
    name.replace("\"", "\"\"");
    h += ";\"" + name + ", °C\"";
  }
  h += "\r\n";
  const size_t n = h.length() < sizeof(s.line) ? h.length() : sizeof(s.line) - 1;
  memcpy(s.line, h.c_str(), n);
  s.len = n;
  s.off = 0;
}

// GET /api/export.csv?range=<s>: full one-minute resolution, streamed in chunks.
static void handleExportCsv(AsyncWebServerRequest *req) {
  if (!allowRead(req)) return;
  const uint32_t range = paramU32(req, "range", 86400);
  if (range < HISTORY_RANGE_MIN || range > HISTORY_RANGE_MAX) return sendError(req, 400, "range: 600..2678400 с");
  if (!history::info().timeValid) return sendError(req, 409, "время ещё не синхронизировано");

  auto st = std::make_shared<CsvState>();
  st->to = (uint32_t)time(nullptr);
  st->after = st->to - range;
  AsyncWebServerResponse *res = req->beginChunkedResponse(
      "text/csv; charset=utf-8", [st](uint8_t *out, size_t maxLen, size_t) -> size_t {
        size_t n = 0;
        while (n < maxLen) {
          if (st->off < st->len) {
            const size_t c = st->len - st->off < maxLen - n ? st->len - st->off : maxLen - n;
            memcpy(out + n, st->line + st->off, c);
            st->off += c;
            n += c;
            continue;
          }
          if (!st->headerDone) {
            st->headerDone = true;
            csvHeaderLine(*st);
            continue;
          }
          if (st->done) break;
          if (st->bi >= st->bn) {
            st->bn = history::read(st->after, st->to, st->batch, 16);
            st->bi = 0;
            if (!st->bn) {
              st->done = true;
              break;
            }
            st->after = st->batch[st->bn - 1].ts;
          }
          csvRecordLine(*st, st->batch[st->bi++]);
        }
        return n;
      });
  char cd[80];
  struct tm lt;
  const time_t now = st->to;
  localtime_r(&now, &lt);
  strftime(cd, sizeof(cd), "attachment; filename=\"co2-history-%Y%m%d-%H%M.csv\"", &lt);
  res->addHeader("Content-Disposition", cd);
  res->addHeader("Cache-Control", "no-store");
  req->send(res);
}

// ------------------------------------------------------------------ API: read

static const char *const FRC_STATE[] = {"none", "pending", "ok", "failed"};

static void fillFrc(JsonObject fo, const FrcStatus &f) {
  fo["state"] = FRC_STATE[f.state];
  fo["target"] = f.targetPpm;
  if (f.beforePpm) fo["before"] = f.beforePpm;
  if (f.state == FrcStatus::Ok) fo["correction"] = f.correctionPpm;
  if (f.state == FrcStatus::Failed) fo["error"] = String(f.error);
  if (f.atMs) fo["ago_s"] = (millis() - f.atMs) / 1000;
}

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
  const history::Info hi = history::info();
  if (hi.co2Min7d) {
    JsonObject m = doc["co2_min_7d"].to<JsonObject>();
    m["value"] = hi.co2Min7d;
    m["ts"] = hi.co2Min7dTs;
    m["days"] = roundf(hi.co2Min7dDays * 10.0f) / 10.0f;
  }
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

  const history::Info hi = history::info();
  JsonObject h = doc["history"].to<JsonObject>();
  h["time_valid"] = hi.timeValid;
  h["ram_records"] = hi.ringRecords;
  h["files"] = hi.files;
  h["bytes"] = hi.bytes;
  h["oldest"] = hi.oldestTs;
  h["last_flush"] = hi.lastFlushTs;
  h["write_errors"] = hi.writeErrors;

  const FrcStatus f = shared::frc();
  if (f.state != FrcStatus::None) fillFrc(doc["frc"].to<JsonObject>(), f);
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
  doc["cal_window"] = a.calWindowMin;
  doc["cal_max_std"] = a.calMaxStdPpm;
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
  if (!in["cal_window"].isNull()) {
    if (!in["cal_window"].is<int>()) return sendError(req, 400, "окно стабильности: целое число минут");
    const int32_t v = in["cal_window"].as<int>();
    if (!calib::validWindow(v)) return sendError(req, 400, "окно стабильности: 2..10 мин");
    a.calWindowMin = v;
  }
  if (!in["cal_max_std"].isNull()) {
    if (!in["cal_max_std"].is<int>()) return sendError(req, 400, "порог разброса: целое число ppm");
    const int32_t v = in["cal_max_std"].as<int>();
    if (!calib::validMaxStd(v)) return sendError(req, 400, "порог разброса: 3..50 ppm");
    a.calMaxStdPpm = v;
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

// ------------------------------------------------------------------ calibration

// Everything the "may we calibrate now" decision needs, computed the same way for the
// page (GET /api/calibration) and for the request itself (POST /api/calibrate).
struct CalibState {
  LiveSnapshot live;
  uint32_t runS = 0;
  uint32_t windowS = 0;
  float maxStd = 0;
  calib::Stats stats;
  calib::Block block = calib::Block::Sensor;
  FrcStatus frc;
};

static CalibState calibState() {
  CalibState c;
  c.live = shared::live();
  const AppSettings a = shared::app();
  c.windowS = a.calWindowMin * 60UL;
  c.maxStd = a.calMaxStdPpm;
  c.runS = c.live.measuringSinceMs ? (millis() - c.live.measuringSinceMs) / 1000 : 0;
  c.stats = calib::windowStats(c.windowS);
  c.frc = shared::frc();
  const bool sensorOk = c.live.status == SensorStatus::Ok && c.live.hasData && !c.live.reading.warmup;
  c.block = calib::readiness(sensorOk, c.frc.state == FrcStatus::Pending, c.runS, c.stats, c.windowS, c.maxStd);
  return c;
}

static void handleCalibration(AsyncWebServerRequest *req) {
  if (!allowRead(req)) return;
  const CalibState c = calibState();

  JsonDocument doc;
  doc["sensor"] = sensorStatusName(c.live.status);
  if (c.live.hasData) {
    doc["co2"] = c.live.reading.co2Ppm;
    doc["warmup"] = c.live.reading.warmup;
  }
  doc["run_s"] = c.runS;
  doc["min_run_s"] = calib::MIN_RUN_S;
  doc["window_s"] = c.windowS;
  doc["max_std"] = c.maxStd;
  doc["min_samples"] = calib::minSamples(c.windowS);
  JsonObject st = doc["stats"].to<JsonObject>();
  st["n"] = c.stats.n;
  if (c.stats.n) {
    st["mean"] = roundf(c.stats.mean * 10.0f) / 10.0f;
    st["std"] = round2(c.stats.std);
  }
  doc["ready"] = c.block == calib::Block::None;
  doc["block"] = calib::blockName(c.block);
  doc["target_min"] = calib::TARGET_MIN_PPM;
  doc["target_max"] = calib::TARGET_MAX_PPM;
  if (c.frc.state != FrcStatus::None) fillFrc(doc["frc"].to<JsonObject>(), c.frc);

  // Raw samples for the live chart: Unix time when the clock is set, else seconds since boot.
  static calib::Sample buf[calib::SAMPLE_CAPACITY];  // only the AsyncTCP task gets here
  const size_t n = calib::samples(buf, calib::SAMPLE_CAPACITY);
  const bool tv = net::timeValid();
  const uint32_t nowMs = millis();
  const long long nowS = tv ? (long long)time(nullptr) : (long long)(nowMs / 1000);
  JsonArray t = doc["t"].to<JsonArray>();
  JsonArray v = doc["v"].to<JsonArray>();
  for (size_t i = 0; i < n; i++) {
    t.add(nowS - (long long)((nowMs - buf[i].atMs) / 1000));
    v.add(buf[i].co2);
  }
  doc["time_valid"] = tv;
  sendJson(req, 200, doc);
}

static void handleCalibrationLog(AsyncWebServerRequest *req) {
  if (!allowRead(req)) return;
  static calib::LogEntry buf[calib::LOG_CAPACITY];  // only the AsyncTCP task gets here
  const size_t n = calib::readLog(buf, calib::LOG_CAPACITY);
  JsonDocument doc;
  JsonArray arr = doc["entries"].to<JsonArray>();
  for (size_t i = 0; i < n; i++) {
    JsonObject o = arr.add<JsonObject>();
    o["ts"] = buf[i].ts;
    o["target"] = buf[i].targetPpm;
    if (buf[i].beforePpm) o["before"] = buf[i].beforePpm;
    if (buf[i].ok) o["correction"] = buf[i].correctionPpm;
    else o["error"] = String(buf[i].error);
  }
  sendJson(req, 200, doc);
}

// Forced recalibration: body {"target": ppm}. Accepted only when the sensor has been
// measuring long enough and the readings are stable; executed by the loop task.
// Poll GET /api/calibration until "frc.state" is no longer "pending".
static void handleCalibrate(AsyncWebServerRequest *req, JsonVariant &body) {
  if (!auth::require(req)) return;
  if (!body["target"].is<int>()) return sendError(req, 400, "укажите эталонное значение, целое число ppm");
  const int t = body["target"].as<int>();
  if (!calib::validTarget(t)) {
    char msg[96];
    snprintf(msg, sizeof(msg), "эталон должен быть от %u до %u ppm", calib::TARGET_MIN_PPM, calib::TARGET_MAX_PPM);
    return sendError(req, 400, msg);
  }
  const CalibState c = calibState();
  char msg[200];
  switch (c.block) {
    case calib::Block::None: break;
    case calib::Block::Busy: return sendError(req, 409, "калибровка уже выполняется");
    case calib::Block::Sensor: return sendError(req, 409, "датчик CO2 не в норме или прогревается");
    case calib::Block::Run:
      snprintf(msg, sizeof(msg), "датчик должен измерять без перерыва не меньше %lu мин (сейчас %lu с)",
               (unsigned long)(calib::MIN_RUN_S / 60), (unsigned long)c.runS);
      return sendError(req, 409, msg);
    case calib::Block::FewSamples:
      snprintf(msg, sizeof(msg), "мало измерений для оценки стабильности: %u из %u", c.stats.n,
               calib::minSamples(c.windowS));
      return sendError(req, 409, msg);
    case calib::Block::Unstable:
      snprintf(msg, sizeof(msg), "показания нестабильны: разброс %.1f ppm при пороге %.0f ppm", c.stats.std, c.maxStd);
      return sendError(req, 409, msg);
  }
  const uint16_t before = (uint16_t)lroundf(c.stats.mean);
  if (!shared::queueFrc((uint16_t)t, before)) return sendError(req, 409, "калибровка уже выполняется");
  LOGW(TAG, "FRC to %d ppm requested (mean %u ppm, std %.1f, n %u)", t, before, c.stats.std, c.stats.n);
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

  auto *calPost = new AsyncCallbackJsonWebHandler("/api/calibrate", handleCalibrate);
  calPost->setMethod(HTTP_POST);
  calPost->setMaxContentLength(128);
  g_server->addHandler(calPost);
  g_server->on("/api/calibration/log", HTTP_GET, handleCalibrationLog);
  g_server->on("/api/calibration", HTTP_GET, handleCalibration);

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

  g_server->on("/api/history", HTTP_GET, handleHistory);
  g_server->on("/api/export.csv", HTTP_GET, handleExportCsv);
  g_server->on("/api/history/reset", HTTP_POST, [](AsyncWebServerRequest *r) {
    if (!auth::require(r)) return;
    shared::queueAction(PendingAction::HistoryReset, 0);
    JsonDocument doc;
    doc["ok"] = true;
    sendJson(r, 200, doc);
  });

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
