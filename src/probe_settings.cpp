#include "probe_settings.h"

#include <Preferences.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "log.h"

static const char *TAG = "settings";
static const char *NS_PROBES = "probes";

bool operator==(const ProbeSettings &a, const ProbeSettings &b) {
  return strcmp(a.name, b.name) == 0 && a.offsetC == b.offsetC && a.alarmLoEnabled == b.alarmLoEnabled &&
         a.alarmLo == b.alarmLo && a.alarmHiEnabled == b.alarmHiEnabled && a.alarmHi == b.alarmHi && a.rom == b.rom;
}

bool validProbeName(const char *n) {
  const size_t len = n ? strlen(n) : 0;
  if (len < 1 || len > PROBE_NAME_MAX) return false;
  for (size_t i = 0; i < len; i++) {
    if ((uint8_t)n[i] < 0x20 || n[i] == 0x7F) return false;
  }
  return true;
}

bool validProbeOffset(float v) { return !isnan(v) && v >= -PROBE_OFFSET_MAX && v <= PROBE_OFFSET_MAX; }

bool validProbeAlarm(float v) { return !isnan(v) && v >= PROBE_T_MIN && v <= PROBE_T_MAX; }

bool validProbeAlarms(bool loOn, float lo, bool hiOn, float hi) {
  if (!validProbeAlarm(lo) || !validProbeAlarm(hi)) return false;
  return !(loOn && hiOn) || lo < hi;
}

void defaultProbeName(uint8_t idx, char *out, size_t len) { snprintf(out, len, "Д%u", (unsigned)(idx + 1)); }

// Keys per socket: n<i> name, o<i> offset, l<i>/L<i> low on/value, h<i>/H<i> high on/value, r<i> ROM.
static void key(char *buf, char prefix, uint8_t idx) { snprintf(buf, 6, "%c%u", prefix, (unsigned)idx); }

ProbeSettings probe_settings::load(uint8_t idx) {
  ProbeSettings s;
  defaultProbeName(idx, s.name, sizeof(s.name));
  Preferences p;
  if (!p.begin(NS_PROBES, false)) {
    LOGE(TAG, "NVS open failed, probe %u uses defaults", idx + 1);
    return s;
  }
  char k[6];
  char name[PROBE_NAME_MAX + 1];
  key(k, 'n', idx);
  if (p.isKey(k) && p.getString(k, name, sizeof(name)) && validProbeName(name)) strlcpy(s.name, name, sizeof(s.name));
  key(k, 'o', idx);
  const float off = p.getFloat(k, 0.0f);
  if (validProbeOffset(off)) s.offsetC = off;
  ProbeSettings a = s;
  key(k, 'l', idx); a.alarmLoEnabled = p.getBool(k, a.alarmLoEnabled);
  key(k, 'L', idx); a.alarmLo = p.getFloat(k, a.alarmLo);
  key(k, 'h', idx); a.alarmHiEnabled = p.getBool(k, a.alarmHiEnabled);
  key(k, 'H', idx); a.alarmHi = p.getFloat(k, a.alarmHi);
  if (validProbeAlarms(a.alarmLoEnabled, a.alarmLo, a.alarmHiEnabled, a.alarmHi)) s = a;
  key(k, 'r', idx);
  s.rom = p.getULong64(k, 0);
  p.end();
  return s;
}

bool probe_settings::save(uint8_t idx, const ProbeSettings &s) {
  Preferences p;
  if (!p.begin(NS_PROBES, false)) {
    LOGE(TAG, "NVS open failed");
    return false;
  }
  char k[6];
  bool ok = true;
  key(k, 'n', idx); ok &= p.putString(k, s.name) > 0;
  key(k, 'o', idx); ok &= p.putFloat(k, s.offsetC) > 0;
  key(k, 'l', idx); ok &= p.putBool(k, s.alarmLoEnabled) > 0;
  key(k, 'L', idx); ok &= p.putFloat(k, s.alarmLo) > 0;
  key(k, 'h', idx); ok &= p.putBool(k, s.alarmHiEnabled) > 0;
  key(k, 'H', idx); ok &= p.putFloat(k, s.alarmHi) > 0;
  key(k, 'r', idx); ok &= p.putULong64(k, s.rom) > 0;
  p.end();
  if (!ok) LOGE(TAG, "NVS write failed (probe %u)", idx + 1);
  return ok;
}
