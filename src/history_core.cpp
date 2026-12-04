#include "history_core.h"

#include <string.h>

namespace hist {

bool headerValid(const FileHeader &h) {
  return memcmp(h.magic, "CO2H", 4) == 0 && h.version == FILE_VERSION && h.recordSize == sizeof(Record) &&
         h.probes == MAX_PROBES;
}

void initHeader(FileHeader &h, const uint64_t roms[MAX_PROBES]) {
  memset(&h, 0, sizeof(h));
  memcpy(h.magic, "CO2H", 4);
  h.version = FILE_VERSION;
  h.recordSize = sizeof(Record);
  h.probes = MAX_PROBES;
  for (uint8_t i = 0; i < MAX_PROBES; i++) h.roms[i] = roms[i];
}

int16_t fToX100(float v) {
  if (isnan(v)) return NO_I16;
  const float s = roundf(v * 100.0f);
  if (s <= -32767.0f || s > 32767.0f) return NO_I16;
  return (int16_t)s;
}

// ---------------------------------------------------------------- accumulator

void Accumulator::addAir(uint16_t co2, float tC, float rh) {
  if (co2 == NO_CO2 || isnan(tC) || isnan(rh)) return;
  co2Sum_ += co2;
  tSum_ += tC;
  rhSum_ += rh;
  airN_++;
}

void Accumulator::addProbe(uint8_t idx, float tC) {
  if (idx >= MAX_PROBES || isnan(tC)) return;
  pSum_[idx] += tC;
  pN_[idx]++;
}

bool Accumulator::empty() const {
  if (airN_) return false;
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    if (pN_[i]) return false;
  }
  return true;
}

Record Accumulator::make(uint32_t ts) const {
  Record r;
  r.ts = ts;
  if (airN_) {
    r.co2 = (uint16_t)((co2Sum_ + airN_ / 2) / airN_);
    r.tempX100 = fToX100(tSum_ / airN_);
    const float rh = rhSum_ / airN_;
    r.rhX100 = (rh >= 0 && rh <= 100) ? (uint16_t)lroundf(rh * 100.0f) : NO_U16;
  } else {
    r.co2 = NO_CO2;
    r.tempX100 = NO_I16;
    r.rhX100 = NO_U16;
  }
  for (uint8_t i = 0; i < MAX_PROBES; i++) r.probeX100[i] = pN_[i] ? fToX100(pSum_[i] / pN_[i]) : NO_I16;
  return r;
}

void Accumulator::reset() { *this = Accumulator(); }

size_t rebase(Record *recs, size_t n, int64_t offset) {
  size_t c = 0;
  for (size_t i = 0; i < n; i++) {
    if (!isRelative(recs[i].ts)) continue;
    const int64_t t = (int64_t)recs[i].ts + offset;
    recs[i].ts = t > 0 ? (uint32_t)t : 0;
    c++;
  }
  return c;
}

// ---------------------------------------------------------------- decimation

uint32_t stepFor(uint32_t rangeS, uint16_t points) {
  if (points == 0) points = 1;
  uint32_t s = (rangeS + points - 1) / points;
  return s < 60 ? 60 : s;
}

Decimator::Decimator(uint32_t from, uint32_t to, uint32_t step, EmitFn emit, void *ctx)
    : from_(from), to_(to), step_(step ? step : 60), emit_(emit), ctx_(ctx) {}

void Decimator::add(const Record &r) {
  if (r.ts <= from_ || r.ts > to_) return;
  const int64_t b = (int64_t)(r.ts - from_ - 1) / step_;
  if (b != bucket_) {
    flushBucket();
    bucket_ = b;
  }
  if (r.co2 != NO_CO2) { co2Sum_ += r.co2; co2N_++; }
  if (r.tempX100 != NO_I16) { tSum_ += r.tempX100 / 100.0; tN_++; }
  if (r.rhX100 != NO_U16) { rhSum_ += r.rhX100 / 100.0; rhN_++; }
  for (uint8_t i = 0; i < MAX_PROBES; i++) {
    if (r.probeX100[i] != NO_I16) { pSum_[i] += r.probeX100[i] / 100.0; pN_[i]++; }
  }
}

void Decimator::flushBucket() {
  if (bucket_ < 0) return;
  const bool any = co2N_ || tN_ || rhN_;
  bool anyP = false;
  for (uint8_t i = 0; i < MAX_PROBES; i++) anyP = anyP || pN_[i];
  if (any || anyP) {
    Point p;
    p.ts = from_ + (uint32_t)bucket_ * step_;
    p.co2 = co2N_ ? (float)(co2Sum_ / co2N_) : NAN;
    p.temp = tN_ ? (float)(tSum_ / tN_) : NAN;
    p.rh = rhN_ ? (float)(rhSum_ / rhN_) : NAN;
    for (uint8_t i = 0; i < MAX_PROBES; i++) p.probe[i] = pN_[i] ? (float)(pSum_[i] / pN_[i]) : NAN;
    emit_(ctx_, p);
  }
  co2Sum_ = tSum_ = rhSum_ = 0;
  co2N_ = tN_ = rhN_ = 0;
  for (uint8_t i = 0; i < MAX_PROBES; i++) { pSum_[i] = 0; pN_[i] = 0; }
  bucket_ = -1;
}

void Decimator::finish() { flushBucket(); }

// ---------------------------------------------------------------- dates
// Civil-from-days / days-from-civil (H. Hinnant, public domain algorithms).

uint32_t yyyymmdd(uint32_t unixTs) {
  int32_t z = (int32_t)(unixTs / 86400) + 719468;
  const int32_t era = z / 146097;
  const uint32_t doe = (uint32_t)(z - era * 146097);
  const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int32_t y = (int32_t)yoe + era * 400;
  const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const uint32_t mp = (5 * doy + 2) / 153;
  const uint32_t d = doy - (153 * mp + 2) / 5 + 1;
  const uint32_t m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) y++;
  return (uint32_t)y * 10000 + m * 100 + d;
}

uint32_t dayStart(uint32_t ymd) {
  int32_t y = (int32_t)(ymd / 10000);
  const uint32_t m = (ymd / 100) % 100, d = ymd % 100;
  if (y < 1970 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
  if (m <= 2) y--;
  const int32_t era = y / 400;
  const uint32_t yoe = (uint32_t)(y - era * 400);
  const uint32_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const int32_t days = era * 146097 + (int32_t)doe - 719468;
  return days < 0 ? 0 : (uint32_t)days * 86400;
}

}  // namespace hist
