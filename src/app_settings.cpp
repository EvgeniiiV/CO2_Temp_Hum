#include "app_settings.h"

#include <Preferences.h>
#include <string.h>

#include "calib_core.h"
#include "log.h"

static const char *TAG = "settings";
static const char *NS_APP = "app";

bool operator==(const AppSettings &a, const AppSettings &b) {
  return a.co2Good == b.co2Good && a.co2Fair == b.co2Fair && a.co2Poor == b.co2Poor &&
         strcmp(a.hostname, b.hostname) == 0 && strcmp(a.tz, b.tz) == 0 && a.readPublic == b.readPublic &&
         a.historyDays == b.historyDays && a.probeResolution == b.probeResolution &&
         a.calWindowMin == b.calWindowMin && a.calMaxStdPpm == b.calMaxStdPpm;
}

bool validCo2Thresholds(int32_t good, int32_t fair, int32_t poor) {
  return good >= CO2_THRESHOLD_MIN && poor <= CO2_THRESHOLD_MAX && good < fair && fair < poor;
}

bool validHostname(const char *h) {
  const size_t n = h ? strlen(h) : 0;
  if (n < 1 || n > 32 || h[0] == '-' || h[n - 1] == '-') return false;
  for (size_t i = 0; i < n; i++) {
    const char c = h[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  }
  return true;
}

bool validTz(const char *tz) {
  const size_t n = tz ? strlen(tz) : 0;
  if (n < 3 || n > 63) return false;
  for (size_t i = 0; i < n; i++) {
    if (tz[i] <= ' ' || tz[i] > '~') return false;
  }
  return true;
}

bool validHistoryDays(int32_t d) { return d >= HISTORY_DAYS_MIN && d <= HISTORY_DAYS_MAX; }

bool validWebPassword(const char *p) {
  const size_t n = p ? strlen(p) : 0;
  if (n < WEB_PASS_MIN || n > WEB_PASS_MAX) return false;
  for (size_t i = 0; i < n; i++) {
    if (p[i] < ' ' || p[i] > '~') return false;
  }
  return true;
}

AppSettings app_settings::load() {
  AppSettings s;
  Preferences p;
  if (!p.begin(NS_APP, false)) {
    LOGE(TAG, "NVS open failed, using defaults");
    return s;
  }
  const uint16_t g = p.getUShort("co2g", s.co2Good);
  const uint16_t f = p.getUShort("co2f", s.co2Fair);
  const uint16_t r = p.getUShort("co2p", s.co2Poor);
  if (validCo2Thresholds(g, f, r)) {
    s.co2Good = g;
    s.co2Fair = f;
    s.co2Poor = r;
  }
  char buf[64];
  if (p.isKey("host") && p.getString("host", buf, sizeof(buf)) && validHostname(buf)) strlcpy(s.hostname, buf, sizeof(s.hostname));
  if (p.isKey("tz") && p.getString("tz", buf, sizeof(buf)) && validTz(buf)) strlcpy(s.tz, buf, sizeof(s.tz));
  s.readPublic = p.getBool("rpub", s.readPublic);
  const uint8_t d = p.getUChar("hdays", s.historyDays);
  if (validHistoryDays(d)) s.historyDays = d;
  const uint8_t res = p.getUChar("pres", s.probeResolution);
  if (res >= 9 && res <= 12) s.probeResolution = res;
  const uint8_t cw = p.getUChar("cwin", s.calWindowMin);
  if (calib::validWindow(cw)) s.calWindowMin = cw;
  const uint8_t cs = p.getUChar("cstd", s.calMaxStdPpm);
  if (calib::validMaxStd(cs)) s.calMaxStdPpm = cs;
  p.end();
  return s;
}

bool app_settings::save(const AppSettings &s) {
  Preferences p;
  if (!p.begin(NS_APP, false)) {
    LOGE(TAG, "NVS open failed");
    return false;
  }
  bool ok = p.putUShort("co2g", s.co2Good) > 0;
  ok &= p.putUShort("co2f", s.co2Fair) > 0;
  ok &= p.putUShort("co2p", s.co2Poor) > 0;
  ok &= p.putString("host", s.hostname) > 0;
  ok &= p.putString("tz", s.tz) > 0;
  ok &= p.putBool("rpub", s.readPublic) > 0;
  ok &= p.putUChar("hdays", s.historyDays) > 0;
  ok &= p.putUChar("pres", s.probeResolution) > 0;
  ok &= p.putUChar("cwin", s.calWindowMin) > 0;
  ok &= p.putUChar("cstd", s.calMaxStdPpm) > 0;
  p.end();
  if (!ok) LOGE(TAG, "NVS write failed");
  return ok;
}
