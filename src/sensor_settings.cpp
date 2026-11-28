#include "sensor_settings.h"

#include <Preferences.h>

#include "log.h"

static const char *TAG = "settings";
static const char *NS_SENSOR = "sensor";

SensorSettings settings::loadSensor() {
  SensorSettings s;
  Preferences p;
  // opened read-write: a read-only open of a missing namespace logs a core error on first boot
  if (!p.begin(NS_SENSOR, false)) {
    LOGE(TAG, "NVS open failed, using defaults");
    return s;
  }
  const float off = p.getFloat("toff", s.tempOffsetC);
  const uint16_t alt = p.getUShort("alt", s.altitudeM);
  const bool asc = p.getBool("asc", s.ascEnabled);
  const uint16_t tgt = p.getUShort("asctgt", s.ascTargetPpm);
  p.end();

  if (validTempOffset(off)) s.tempOffsetC = off; else LOGW(TAG, "stored temp offset %.2f invalid, ignored", off);
  if (validAltitude(alt)) s.altitudeM = alt; else LOGW(TAG, "stored altitude %u invalid, ignored", alt);
  s.ascEnabled = asc;
  if (validAscTarget(tgt)) s.ascTargetPpm = tgt; else LOGW(TAG, "stored ASC target %u invalid, ignored", tgt);
  return s;
}

bool settings::saveSensor(const SensorSettings &s) {
  Preferences p;
  if (!p.begin(NS_SENSOR, false)) {
    LOGE(TAG, "NVS open failed");
    return false;
  }
  // Preferences skips the flash write when the value is unchanged.
  bool ok = p.putFloat("toff", s.tempOffsetC) > 0;
  ok &= p.putUShort("alt", s.altitudeM) > 0;
  ok &= p.putBool("asc", s.ascEnabled) > 0;
  ok &= p.putUShort("asctgt", s.ascTargetPpm) > 0;
  p.end();
  if (!ok) LOGE(TAG, "NVS write failed");
  return ok;
}
