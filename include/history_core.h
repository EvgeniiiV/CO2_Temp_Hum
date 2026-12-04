#pragma once

// History building blocks without Arduino dependencies (unit-testable natively):
// record format, ring buffer, minute accumulator, timestamp rebasing, decimation, dates.

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"

namespace hist {

// "No data" markers (SPEC: 0x8000 for the signed fields).
constexpr uint16_t NO_CO2 = 0;
constexpr int16_t NO_I16 = INT16_MIN;  // 0x8000
constexpr uint16_t NO_U16 = 0xFFFF;

// Unix time below this is "seconds since boot": the clock was not set yet (NTP pending).
constexpr uint32_t EPOCH_VALID_MIN = 1700000000UL;
inline bool isRelative(uint32_t ts) { return ts < EPOCH_VALID_MIN; }

#pragma pack(push, 1)
// One minute of data (mean of up to 12 samples). 10 + 2 * MAX_PROBES bytes.
struct Record {
  uint32_t ts;        // Unix time at the end of the minute (or seconds since boot, see isRelative)
  uint16_t co2;       // ppm, NO_CO2 = none
  int16_t tempX100;   // air temperature, 0.01 C
  uint16_t rhX100;    // 0.01 %RH
  int16_t probeX100[MAX_PROBES];  // probe socket temperatures, 0.01 C
};

// Header of every /hist/YYYYMMDD.bin file. Records follow, ascending ts.
struct FileHeader {
  char magic[4];       // "CO2H"
  uint8_t version;     // FILE_VERSION
  uint8_t recordSize;  // sizeof(Record)
  uint8_t probes;      // MAX_PROBES
  uint8_t reserved;
  uint64_t roms[MAX_PROBES];  // probe in each socket (slot) when the file was created, 0 = none
};
#pragma pack(pop)

static_assert(sizeof(Record) == 10 + 2 * MAX_PROBES, "record must stay packed");
constexpr uint8_t FILE_VERSION = 1;

bool headerValid(const FileHeader &h);
void initHeader(FileHeader &h, const uint64_t roms[MAX_PROBES]);

// ---------------------------------------------------------------- ring buffer
// Fixed-capacity FIFO; index 0 is the oldest element. Not thread-safe.
template <typename T, size_t N>
class Ring {
 public:
  void push(const T &v) {
    buf_[(start_ + size_) % N] = v;
    if (size_ < N) size_++;
    else start_ = (start_ + 1) % N;
  }
  void clear() { start_ = size_ = 0; }
  size_t size() const { return size_; }
  static constexpr size_t capacity() { return N; }
  bool empty() const { return size_ == 0; }
  T &operator[](size_t i) { return buf_[(start_ + i) % N]; }
  const T &operator[](size_t i) const { return buf_[(start_ + i) % N]; }
  const T &back() const { return (*this)[size_ - 1]; }

 private:
  T buf_[N];
  size_t start_ = 0;
  size_t size_ = 0;
};

// Index of the first element with ts > afterTs (elements sorted by ts), size() if none.
template <typename R>
size_t upperBound(const R &ring, uint32_t afterTs) {
  size_t lo = 0, hi = ring.size();
  while (lo < hi) {
    const size_t mid = (lo + hi) / 2;
    if (ring[mid].ts <= afterTs) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

// ---------------------------------------------------------------- minute accumulator
class Accumulator {
 public:
  void addAir(uint16_t co2, float tC, float rh);
  void addProbe(uint8_t idx, float tC);
  bool empty() const;
  // Mean of the collected samples; fields without samples get the "no data" marker.
  Record make(uint32_t ts) const;
  void reset();

 private:
  uint32_t co2Sum_ = 0;
  float tSum_ = 0, rhSum_ = 0;
  uint16_t airN_ = 0;
  float pSum_[MAX_PROBES] = {};
  uint16_t pN_[MAX_PROBES] = {};
};

// Convert relative timestamps (seconds since boot) to Unix time: ts += offset.
// offset = unix_now - uptime_s_now. Returns how many records were converted.
size_t rebase(Record *recs, size_t n, int64_t offset);

// ---------------------------------------------------------------- decimation
struct Point {
  uint32_t ts;  // bucket start
  float co2, temp, rh;
  float probe[MAX_PROBES];  // NAN = no data
};

// Averages ascending records with from < ts <= to into buckets of `step` seconds starting
// at `from`. Buckets without any data are not emitted (the client shows a gap).
// Align `from` to a multiple of step (alignedFrom) so buckets stay put between requests.
class Decimator {
 public:
  typedef void (*EmitFn)(void *ctx, const Point &p);
  Decimator(uint32_t from, uint32_t to, uint32_t step, EmitFn emit, void *ctx);
  uint32_t step() const { return step_; }
  void add(const Record &r);
  void finish();

 private:
  void flushBucket();
  uint32_t from_, to_, step_;
  EmitFn emit_;
  void *ctx_;
  int64_t bucket_ = -1;
  double co2Sum_ = 0, tSum_ = 0, rhSum_ = 0, pSum_[MAX_PROBES] = {};
  uint32_t co2N_ = 0, tN_ = 0, rhN_ = 0, pN_[MAX_PROBES] = {};
};

// Bucket length for a range: ceil(range / points), at least 60 s (one record).
uint32_t stepFor(uint32_t rangeS, uint16_t points);
inline uint32_t alignedFrom(uint32_t to, uint32_t rangeS, uint32_t step) { return (to - rangeS) / step * step; }

// ---------------------------------------------------------------- dates (UTC)
uint32_t yyyymmdd(uint32_t unixTs);
// Unix time of 00:00 UTC of a YYYYMMDD date, 0 if invalid.
uint32_t dayStart(uint32_t ymd);

inline float x100ToF(int16_t v) { return v == NO_I16 ? NAN : v / 100.0f; }
int16_t fToX100(float v);  // NO_I16 for NAN or out of range

}  // namespace hist
