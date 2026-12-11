// NVS storage of the probe offset table (the table logic is in probe_offsets.cpp).

#include <Preferences.h>

#include "log.h"
#include "probe_offsets.h"
#include "probe_settings.h"

namespace probe_offsets {

static const char *TAG = "settings";
static const char *NS = "probes";
static const char *KEY = "offs";  // blob of Entry[n]

Table load() {
  Table t;
  Preferences p;
  if (!p.begin(NS, true)) return t;  // namespace may not exist yet
  const size_t len = p.isKey(KEY) ? p.getBytesLength(KEY) : 0;
  if (len && len % sizeof(Entry) == 0 && len <= sizeof(t.e)) {
    p.getBytes(KEY, t.e, len);
    t.n = len / sizeof(Entry);
    // drop anything invalid (corrupted or from an older format)
    uint8_t k = 0;
    for (uint8_t i = 0; i < t.n; i++) {
      if (t.e[i].rom && validProbeOffset(t.e[i].offsetC) && t.e[i].offsetC != 0.0f) t.e[k++] = t.e[i];
    }
    t.n = k;
  } else if (len) {
    LOGW(TAG, "probe offset table has a wrong size (%u), ignored", (unsigned)len);
  }
  p.end();
  return t;
}

bool save(const Table &t) {
  Preferences p;
  if (!p.begin(NS, false)) {
    LOGE(TAG, "NVS open failed");
    return false;
  }
  bool ok;
  if (t.n) ok = p.putBytes(KEY, t.e, sizeof(Entry) * t.n) == sizeof(Entry) * t.n;
  else ok = !p.isKey(KEY) || p.remove(KEY);
  p.end();
  if (!ok) LOGE(TAG, "NVS write failed (probe offsets)");
  return ok;
}

}  // namespace probe_offsets
