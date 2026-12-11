#include "probes.h"

#include <math.h>

#include "ds18b20_parse.h"
#include "log.h"
#include "probe_offsets.h"

static const char *TAG = "probes";

using ds18b20::Result;

// Value is dropped after this many failed cycles in a row (~15 s).
static constexpr uint8_t ERRORS_TO_DROP_VALUE = 3;
// A single failed cycle is tolerated silently (LED stays on); from the second one on: Error.
static constexpr uint8_t ERRORS_TO_SHOW = 2;
// Missed presence pulses in a row before the socket is declared empty.
static constexpr uint8_t MISSES_TO_ABSENT = 2;

const char *probeStatusName(ProbeStatus s) {
  switch (s) {
    case ProbeStatus::Absent: return "absent";
    case ProbeStatus::Starting: return "starting";
    case ProbeStatus::Ok: return "ok";
    case ProbeStatus::Error: return "error";
  }
  return "?";
}

static void romToStr(uint64_t rom, char *out, size_t len) {
  snprintf(out, len, "%08lx%08lx", (unsigned long)(rom >> 32), (unsigned long)(rom & 0xFFFFFFFFUL));
}

namespace {

// Offsets of all known probes by ROM code (loop task only).
probe_offsets::Table g_offsets;

class Socket {
 public:
  void begin(uint8_t idx, int8_t pin, const ProbeSettings &s) {
    idx_ = idx;
    pin_ = pin;
    settings_ = s;
    settings_.offsetC = probe_offsets::lookup(g_offsets, s.rom);  // until the probe is detected
    ow_.begin((uint8_t)pin);
    nextCycleAt_ = millis() + 200u * idx;  // stagger sockets
  }

  void loop(uint32_t now, uint8_t bits) {
    if (converting_) {
      if ((int32_t)(now - convDoneAt_) >= 0) {
        converting_ = false;
        readResult(now);
      }
      return;
    }
    if ((int32_t)(now - nextCycleAt_) < 0) return;
    nextCycleAt_ = now + PROBE_POLL_MS;
    cycle(now, bits);
  }

  void rescan() { needDetect_ = true; nextCycleAt_ = millis(); }

  void apply(const ProbeSettings &in) {
    ProbeSettings s = in;
    s.rom = settings_.rom;  // the ROM binding is owned by the driver
    // The offset belongs to the probe now in the socket; without one it cannot be bound.
    if (haveRom_ && r_.rom) {
      if (probe_offsets::set(g_offsets, r_.rom, s.offsetC)) probe_offsets::save(g_offsets);
    } else if (s.offsetC != settings_.offsetC) {
      LOGW(TAG, "socket %u: no probe, offset change ignored", idx_ + 1);
      s.offsetC = settings_.offsetC;
    }
    settings_ = s;
    if (r_.hasValue) r_.tempC = r_.rawC + settings_.offsetC;
    updateAlarm();
    probe_settings::save(idx_, settings_);
    changed_ = true;
  }

  const ProbeReading &reading() const { return r_; }
  const ProbeSettings &settings() const { return settings_; }
  bool takeChanged() {
    const bool c = changed_;
    changed_ = false;
    return c;
  }

 private:
  void cycle(uint32_t now, uint8_t bits) {
    if (!ow_.reset()) {
      if (r_.status == ProbeStatus::Absent || ++misses_ >= MISSES_TO_ABSENT) setAbsent();
      else fail("no presence pulse");
      return;
    }
    misses_ = 0;
    if ((!haveRom_ || needDetect_) && !detect()) return;
    if ((!configured_ || configuredBits_ != bits) && !configure(bits)) return;
    if (!ow_.reset()) { fail("no presence pulse"); return; }
    ow_.select(rom_);
    ow_.write(ds18b20::CMD_CONVERT_T, 0);  // VDD-powered: no strong pull-up needed
    const uint32_t t = ds18b20::conversionTimeMs(bits);
    convDoneAt_ = now + t + t / 10 + 5;
    converting_ = true;
  }

  bool detect() {
    uint8_t rom[8];
    ow_.reset_search();
    if (!ow_.search(rom)) { fail("ROM search failed"); return false; }
    if (!ds18b20::romCrcValid(rom)) { fail("ROM CRC error"); return false; }
    if (rom[0] != ds18b20::FAMILY_DS18B20) {
      char why[40];
      snprintf(why, sizeof(why), "not a DS18B20 (family 0x%02x)", rom[0]);
      fail(why);
      return false;
    }
    uint8_t other[8];
    const bool multiple = ow_.search(other) && ds18b20::romCrcValid(other);
    if (multiple && !r_.multiple) LOGW(TAG, "socket %u: more than one device on GPIO%d, using the first", idx_ + 1, pin_);
    r_.multiple = multiple;

    const uint64_t id = ds18b20::romToU64(rom);
    char romStr[20];
    romToStr(id, romStr, sizeof(romStr));
    if (!haveRom_ || id != r_.rom) {
      LOGI(TAG, "socket %u (GPIO%d): probe %s found", idx_ + 1, pin_, romStr);
      r_.hasValue = false;
      r_.status = ProbeStatus::Starting;
    }
    memcpy(rom_, rom, sizeof(rom_));
    r_.rom = id;
    haveRom_ = true;
    needDetect_ = false;
    configured_ = false;

    // The probe brings its own offset, whichever socket it is plugged into.
    const float off = probe_offsets::lookup(g_offsets, id);
    if (settings_.rom != id || settings_.offsetC != off) {
      if (settings_.offsetC != off) LOGI(TAG, "socket %u: probe %s, offset %+.2f C", idx_ + 1, romStr, off);
      settings_.offsetC = off;
      settings_.rom = id;
      probe_settings::save(idx_, settings_);
      changed_ = true;
    }
    return true;
  }

  // Resolution and the TH/TL marker go to the scratchpad only (never copy_scratchpad -> EEPROM).
  bool configure(uint8_t bits) {
    if (!ow_.reset()) { fail("no presence pulse"); return false; }
    ow_.select(rom_);
    ow_.write(ds18b20::CMD_WRITE_SCRATCHPAD);
    ow_.write(ds18b20::MARKER_TH);
    ow_.write(ds18b20::MARKER_TL);
    ow_.write(ds18b20::configByte(bits));
    configured_ = true;
    configuredBits_ = bits;
    firstSample_ = true;
    return true;
  }

  void readResult(uint32_t now) {
    if (!ow_.reset()) { fail("no presence pulse"); return; }
    uint8_t sp[9];
    ow_.select(rom_);
    ow_.write(ds18b20::CMD_READ_SCRATCHPAD);
    ow_.read_bytes(sp, sizeof(sp));

    int16_t raw = 0;
    const Result res = ds18b20::parseScratchpad(sp, firstSample_, raw);
    if (res == Result::Ok) {
      firstSample_ = false;
      consecutive_ = 0;
      r_.rawC = ds18b20::rawToC(raw);
      r_.tempC = r_.rawC + settings_.offsetC;
      r_.hasValue = true;
      r_.atMs = now;
      r_.seq++;
      r_.status = ProbeStatus::Ok;
      r_.lastError[0] = '\0';
      updateAlarm();
      return;
    }
    if (res == Result::PowerOnReset) {
      // Not a measurement (+85 C reset value or EEPROM defaults): reconfigure and read again now.
      LOGI(TAG, "socket %u: probe was power-cycled, sample discarded", idx_ + 1);
      configured_ = false;
      nextCycleAt_ = now;
    }
    fail(ds18b20::resultName(res));
  }

  void fail(const char *why) {
    r_.errors++;
    if (consecutive_ < 255) consecutive_++;
    strlcpy(r_.lastError, why, sizeof(r_.lastError));
    if (consecutive_ >= ERRORS_TO_SHOW && r_.status != ProbeStatus::Starting) r_.status = ProbeStatus::Error;
    if (consecutive_ >= ERRORS_TO_DROP_VALUE) {
      r_.hasValue = false;
      r_.alarm = ProbeAlarm::None;
      if (r_.status == ProbeStatus::Starting) r_.status = ProbeStatus::Error;
    }
    if (consecutive_ == ERRORS_TO_SHOW) LOGW(TAG, "socket %u: %s", idx_ + 1, why);
    needDetect_ = true;  // a swapped probe no longer answers its old ROM: search again
  }

  void setAbsent() {
    if (r_.status != ProbeStatus::Absent) LOGI(TAG, "socket %u (GPIO%d): no probe", idx_ + 1, pin_);
    r_.status = ProbeStatus::Absent;
    r_.hasValue = false;
    r_.alarm = ProbeAlarm::None;
    r_.rom = 0;
    r_.multiple = false;
    r_.lastError[0] = '\0';
    haveRom_ = false;
    configured_ = false;
    needDetect_ = true;
    consecutive_ = 0;
    misses_ = 0;
  }

  void updateAlarm() {
    r_.alarm = ProbeAlarm::None;
    if (!r_.hasValue) return;
    if (settings_.alarmLoEnabled && r_.tempC < settings_.alarmLo) r_.alarm = ProbeAlarm::Low;
    if (settings_.alarmHiEnabled && r_.tempC > settings_.alarmHi) r_.alarm = ProbeAlarm::High;
  }

  OneWire ow_;
  uint8_t idx_ = 0;
  int8_t pin_ = -1;
  ProbeSettings settings_;
  ProbeReading r_;
  uint8_t rom_[8] = {};
  bool haveRom_ = false;
  bool needDetect_ = true;
  bool configured_ = false;
  uint8_t configuredBits_ = 0;
  bool firstSample_ = true;
  bool converting_ = false;
  bool changed_ = false;
  uint8_t consecutive_ = 0;
  uint8_t misses_ = 0;
  uint32_t convDoneAt_ = 0;
  uint32_t nextCycleAt_ = 0;
};

Socket g_sockets[MAX_PROBES];
uint8_t g_bits = DEFAULT_PROBE_RESOLUTION;

}  // namespace

void probes::begin(const ProbeSettings settings[MAX_PROBES], uint8_t resolutionBits) {
  g_bits = ds18b20::validResolution(resolutionBits) ? resolutionBits : DEFAULT_PROBE_RESOLUTION;
  g_offsets = probe_offsets::load();
  // Migration from per-socket offsets (firmware <= 0.7.0): move them to their probes.
  bool migrated = false;
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    const ProbeSettings &s = settings[i];
    if (s.rom && s.offsetC != 0.0f && !probe_offsets::contains(g_offsets, s.rom)) {
      migrated |= probe_offsets::set(g_offsets, s.rom, s.offsetC);
    }
  }
  if (migrated) {
    probe_offsets::save(g_offsets);
    LOGI(TAG, "socket offsets moved to the probe offset table");
  }
  LOGI(TAG, "offsets known for %u probe(s)", g_offsets.n);
  for (uint8_t i = 0; i < MAX_PROBES; i++) g_sockets[i].begin(i, PROBE_PINS[i], settings[i]);
  LOGI(TAG, "%u socket(s), %u-bit resolution, poll every %lu s", (unsigned)MAX_PROBES, g_bits,
       (unsigned long)(PROBE_POLL_MS / 1000));
}

void probes::loop() {
  const uint32_t now = millis();
  for (auto &s : g_sockets) s.loop(now, g_bits);
}

void probes::rescan() {
  LOGI(TAG, "rescan requested");
  for (auto &s : g_sockets) s.rescan();
}

void probes::setResolution(uint8_t bits) {
  if (!ds18b20::validResolution(bits) || bits == g_bits) return;
  g_bits = bits;
  LOGI(TAG, "resolution set to %u bit", bits);
}

void probes::applySettings(uint8_t idx, const ProbeSettings &s) {
  if (idx < MAX_PROBES) g_sockets[idx].apply(s);
}

const ProbeReading &probes::reading(uint8_t idx) { return g_sockets[idx].reading(); }

const ProbeSettings &probes::settings(uint8_t idx) { return g_sockets[idx].settings(); }

uint32_t probes::takeSettingsChangedMask() {
  uint32_t m = 0;
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    if (g_sockets[i].takeChanged()) m |= 1u << i;
  }
  return m;
}
