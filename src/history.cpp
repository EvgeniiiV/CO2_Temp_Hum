#include "history.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdlib.h>
#include <time.h>

#include "log.h"
#include "net.h"
#include "probes.h"
#include "shared_state.h"

using hist::Record;

static const char *TAG = "history";
static const char *HIST_DIR = "/hist";
static constexpr uint32_t MINUTE_MS = 60000;
static constexpr uint32_t DAY_S = 86400;
static constexpr size_t MAX_FILES = 64;  // more than the 30-day maximum retention

// 1440 x 14 B = 20 KB in .bss. Guarded by g_mtx together with every LittleFS access
// to /hist and g_info (writers: loop task; readers: web task).
static hist::Ring<Record, HISTORY_RING_RECORDS> g_ring;
static SemaphoreHandle_t g_mtx = nullptr;
static history::Info g_info;
static uint32_t g_lastFlushedTs = 0;  // newest ts on flash
static bool g_synced = false;         // ring holds Unix times (clock set)

// loop task only
static hist::Accumulator g_acc;
static uint32_t g_windowStart = 0;
static uint32_t g_lastFlushMs = 0;

namespace {
struct Lock {
  Lock() { xSemaphoreTake(g_mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(g_mtx); }
};
}  // namespace

static void pathFor(uint32_t ymd, char *buf, size_t len) { snprintf(buf, len, "%s/%08lu.bin", HIST_DIR, (unsigned long)ymd); }

static uint32_t nowUnix() { return (uint32_t)time(nullptr); }

// Keeps timestamps strictly ascending (the reader relies on it) even if NTP steps back.
static void pushLocked(Record r) {
  if (!g_ring.empty()) {
    const uint32_t last = g_ring.back().ts;
    if (hist::isRelative(r.ts) == hist::isRelative(last) && r.ts <= last) r.ts = last + 1;
  }
  g_ring.push(r);
}

// Open a day file and check its header. Returns record count, or -1 if missing/invalid.
static int32_t openDay(uint32_t ymd, File &f) {
  char path[32];
  pathFor(ymd, path, sizeof(path));
  if (!LittleFS.exists(path)) return -1;
  f = LittleFS.open(path, "r");
  if (!f) return -1;
  hist::FileHeader h;
  if (f.read((uint8_t *)&h, sizeof(h)) != sizeof(h) || !hist::headerValid(h)) {
    f.close();
    return -1;
  }
  return (int32_t)((f.size() - sizeof(h)) / sizeof(Record));
}

// Records with afterTs < ts <= toTs from the day files. Caller holds the lock.
static size_t readFilesLocked(uint32_t afterTs, uint32_t toTs, Record *out, size_t max) {
  if (toTs <= afterTs) return 0;
  size_t n = 0;
  for (uint32_t day = (afterTs + 1) / DAY_S; day <= toTs / DAY_S && n < max; day++) {
    File f;
    const int32_t count = openDay(hist::yyyymmdd(day * DAY_S), f);
    if (count <= 0) continue;
    // first record with ts > afterTs (records in a file are ascending)
    size_t lo = 0, hi = (size_t)count;
    while (lo < hi) {
      const size_t mid = (lo + hi) / 2;
      uint32_t ts = 0;
      f.seek(sizeof(hist::FileHeader) + mid * sizeof(Record));
      f.read((uint8_t *)&ts, sizeof(ts));
      if (ts <= afterTs) lo = mid + 1;
      else hi = mid;
    }
    f.seek(sizeof(hist::FileHeader) + lo * sizeof(Record));
    for (size_t i = lo; i < (size_t)count && n < max; i++) {
      Record r;
      if (f.read((uint8_t *)&r, sizeof(r)) != sizeof(r)) break;
      if (r.ts > toTs) break;
      out[n++] = r;
    }
    f.close();
  }
  return n;
}

// Newest record ts on flash (today's or yesterday's file). Caller holds the lock.
static uint32_t newestOnFlashLocked(uint32_t now) {
  for (int back = 0; back <= 1; back++) {
    File f;
    const int32_t count = openDay(hist::yyyymmdd(now - back * DAY_S), f);
    if (count <= 0) continue;
    uint32_t ts = 0;
    f.seek(sizeof(hist::FileHeader) + (count - 1) * sizeof(Record));
    f.read((uint8_t *)&ts, sizeof(ts));
    f.close();
    return ts;
  }
  return 0;
}

// List day files (sorted). Caller holds the lock.
static size_t listDaysLocked(uint32_t *days, uint32_t *sizes, size_t max, uint32_t &totalBytes) {
  totalBytes = 0;
  size_t n = 0;
  File dir = LittleFS.open(HIST_DIR);
  if (!dir || !dir.isDirectory()) return 0;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    const uint32_t ymd = strtoul(f.name(), nullptr, 10);
    const uint32_t sz = f.size();
    f.close();
    totalBytes += sz;
    if (n < max && hist::dayStart(ymd)) {
      days[n] = ymd;
      sizes[n] = sz;
      n++;
    }
  }
  // insertion sort: a few dozen entries
  for (size_t i = 1; i < n; i++) {
    for (size_t j = i; j > 0 && days[j - 1] > days[j]; j--) {
      const uint32_t d = days[j]; days[j] = days[j - 1]; days[j - 1] = d;
      const uint32_t s = sizes[j]; sizes[j] = sizes[j - 1]; sizes[j - 1] = s;
    }
  }
  return n;
}

static void removeDayLocked(uint32_t ymd, const char *why) {
  char path[32];
  pathFor(ymd, path, sizeof(path));
  if (LittleFS.remove(path)) LOGI(TAG, "removed %s (%s)", path, why);
  else LOGW(TAG, "cannot remove %s", path);
}

// Retention by age and by free space, then refresh the file statistics.
static void housekeepingLocked(uint32_t now) {
  uint32_t days[MAX_FILES], sizes[MAX_FILES], total = 0;
  size_t n = listDaysLocked(days, sizes, MAX_FILES, total);
  const uint32_t keepDays = shared::app().historyDays;
  const uint32_t today = hist::yyyymmdd(now);
  size_t first = 0;
  while (first < n && hist::dayStart(days[first]) + DAY_S <= now - keepDays * DAY_S) {
    removeDayLocked(days[first], "older than retention");
    total -= sizes[first];
    first++;
  }
  while (first < n && days[first] != today &&
         LittleFS.totalBytes() - LittleFS.usedBytes() < HISTORY_MIN_FREE_BYTES) {
    removeDayLocked(days[first], "low space");
    total -= sizes[first];
    first++;
  }
  g_info.files = n - first;
  g_info.bytes = total;
  g_info.oldestTs = 0;
  if (first < n) {
    File f;
    if (openDay(days[first], f) > 0) {
      f.seek(sizeof(hist::FileHeader));
      f.read((uint8_t *)&g_info.oldestTs, sizeof(uint32_t));
      f.close();
    }
  }
  if (!g_info.oldestTs && !g_ring.empty()) g_info.oldestTs = g_ring[0].ts;
}

// The clock was just set: convert pending records to Unix time, then load the last 24 h
// from flash in front of them.
static void onClockSet() {
  const uint32_t now = nowUnix();
  const int64_t offset = (int64_t)now - (int64_t)(millis() / 1000);
  Lock l;
  const size_t n = g_ring.size();
  Record *pending = n ? (Record *)malloc(n * sizeof(Record)) : nullptr;
  size_t kept = 0;
  if (pending) {
    for (size_t i = 0; i < n; i++) pending[i] = g_ring[i];
    hist::rebase(pending, n, offset);
    kept = n;
  } else if (n) {
    LOGE(TAG, "no memory to rebase %u pending records, dropping them", (unsigned)n);
  }
  g_ring.clear();
  g_synced = true;
  g_lastFlushedTs = newestOnFlashLocked(now);
  g_info.lastFlushTs = g_lastFlushedTs;

  // flash records of the last 24 h older than the first pending one
  const uint32_t limit = kept ? pending[0].ts - 1 : now;
  uint32_t after = now - DAY_S;
  Record buf[32];
  size_t loaded = 0;
  for (;;) {
    const size_t got = readFilesLocked(after, limit, buf, 32);
    if (!got) break;
    for (size_t i = 0; i < got; i++) pushLocked(buf[i]);
    loaded += got;
    after = buf[got - 1].ts;
  }
  for (size_t i = 0; i < kept; i++) pushLocked(pending[i]);
  free(pending);
  housekeepingLocked(now);
  LOGI(TAG, "clock set: %u pending record(s) rebased, %u loaded from flash, newest on flash %lu", (unsigned)kept,
       (unsigned)loaded, (unsigned long)g_lastFlushedTs);
}

static void computeMin7d() {
  const uint32_t now = nowUnix();
  const uint32_t from = now - 7 * DAY_S;
  Record *buf = (Record *)malloc(128 * sizeof(Record));
  if (!buf) return;
  uint16_t minV = 0;
  uint32_t minTs = 0, earliest = 0;
  uint32_t after = from;
  for (;;) {
    const size_t got = history::read(after, now, buf, 128);
    if (!got) break;
    for (size_t i = 0; i < got; i++) {
      if (buf[i].co2 == hist::NO_CO2) continue;
      if (!earliest) earliest = buf[i].ts;
      if (!minV || buf[i].co2 < minV) {
        minV = buf[i].co2;
        minTs = buf[i].ts;
      }
    }
    after = buf[got - 1].ts;
  }
  free(buf);
  Lock l;
  g_info.co2Min7d = minV;
  g_info.co2Min7dTs = minTs;
  g_info.co2Min7dDays = earliest ? (now - earliest) / 86400.0f : 0;
}

// ------------------------------------------------------------------ public

void history::begin() {
  g_mtx = xSemaphoreCreateMutex();
  if (!LittleFS.exists(HIST_DIR) && !LittleFS.mkdir(HIST_DIR)) LOGE(TAG, "cannot create %s", HIST_DIR);
  g_windowStart = millis();
  g_lastFlushMs = millis();
  LOGI(TAG, "RAM buffer %u records (%u B), record %u B", (unsigned)HISTORY_RING_RECORDS,
       (unsigned)sizeof(g_ring), (unsigned)sizeof(Record));
}

void history::addAir(uint16_t co2, float tempC, float rhPct) { g_acc.addAir(co2, tempC, rhPct); }

void history::addProbe(uint8_t idx, float tempC) { g_acc.addProbe(idx, tempC); }

void history::loop() {
  const uint32_t ms = millis();
  if (ms - g_windowStart >= MINUTE_MS) {
    g_windowStart += MINUTE_MS;
    if (ms - g_windowStart >= MINUTE_MS) g_windowStart = ms;  // loop was blocked: resync
    if (!g_acc.empty()) {
      const Record r = g_acc.make(g_synced ? nowUnix() : ms / 1000);
      Lock l;
      pushLocked(r);
    }
    g_acc.reset();
  }

  if (!g_synced && net::timeValid()) {
    onClockSet();
    computeMin7d();
    g_lastFlushMs = ms;
  }

  if (g_synced && ms - g_lastFlushMs >= HISTORY_FLUSH_MS) {
    g_lastFlushMs = ms;
    flush();
    {
      Lock l;
      housekeepingLocked(nowUnix());
    }
    computeMin7d();
  }
}

void history::flush() {
  if (!g_mtx) return;
  Lock l;
  if (!g_synced) return;
  size_t i = hist::upperBound(g_ring, g_lastFlushedTs);
  const size_t size = g_ring.size();
  if (i >= size) return;

  uint64_t roms[MAX_PROBES];
  for (uint8_t p = 0; p < MAX_PROBES; p++) roms[p] = probes::reading(p).rom;

  size_t written = 0;
  while (i < size) {
    const uint32_t ymd = hist::yyyymmdd(g_ring[i].ts);
    size_t j = i;
    while (j < size && hist::yyyymmdd(g_ring[j].ts) == ymd) j++;

    char path[32];
    pathFor(ymd, path, sizeof(path));
    File check;
    const bool valid = openDay(ymd, check) >= 0;
    if (valid) check.close();
    else if (LittleFS.exists(path)) {
      LOGW(TAG, "%s has an unknown format, replacing it", path);
      LittleFS.remove(path);
    }
    File f = LittleFS.open(path, valid ? "a" : "w");
    bool ok = (bool)f;
    if (ok && !valid) {
      hist::FileHeader h;
      hist::initHeader(h, roms);
      ok = f.write((const uint8_t *)&h, sizeof(h)) == sizeof(h);
    }
    for (size_t k = i; ok && k < j; k++) ok = f.write((const uint8_t *)&g_ring[k], sizeof(Record)) == sizeof(Record);
    if (f) f.close();
    if (!ok) {
      g_info.writeErrors++;
      LOGE(TAG, "write to %s failed (%u errors so far)", path, (unsigned)g_info.writeErrors);
      break;
    }
    g_lastFlushedTs = g_ring[j - 1].ts;
    written += j - i;
    i = j;
  }
  g_info.lastFlushTs = g_lastFlushedTs;
  if (written) LOGI(TAG, "saved %u record(s) to flash", (unsigned)written);
}

void history::reset() {
  Lock l;
  uint32_t days[MAX_FILES], sizes[MAX_FILES], total = 0;
  const size_t n = listDaysLocked(days, sizes, MAX_FILES, total);
  for (size_t i = 0; i < n; i++) removeDayLocked(days[i], "history reset");
  g_ring.clear();
  g_acc.reset();
  g_lastFlushedTs = 0;
  const uint32_t errors = g_info.writeErrors;
  g_info = Info();
  g_info.writeErrors = errors;
  LOGW(TAG, "history cleared");
}

size_t history::read(uint32_t afterTs, uint32_t toTs, Record *out, size_t max) {
  if (!g_mtx || !max) return 0;
  Lock l;
  if (!g_synced) return 0;
  const uint32_t ringOldest = g_ring.empty() ? UINT32_MAX : g_ring[0].ts;
  size_t n = 0;
  if (afterTs + 1 < ringOldest) {
    const uint32_t fileTo = toTs < ringOldest - 1 ? toTs : ringOldest - 1;
    n = readFilesLocked(afterTs, fileTo, out, max);
    if (n || toTs < ringOldest) return n;
    afterTs = ringOldest - 1;
  }
  for (size_t i = hist::upperBound(g_ring, afterTs); i < g_ring.size() && n < max && g_ring[i].ts <= toTs; i++) {
    out[n++] = g_ring[i];
  }
  return n;
}

history::Info history::info() {
  if (!g_mtx) return Info();
  Lock l;
  Info i = g_info;
  i.timeValid = g_synced;
  i.ringRecords = g_ring.size();
  if (!i.oldestTs && !g_ring.empty()) i.oldestTs = g_ring[0].ts;
  return i;
}
