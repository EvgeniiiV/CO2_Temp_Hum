// History core: ring buffer, minute accumulator, timestamp rebasing after NTP,
// decimation, dates, file header.

#include <math.h>
#include <unity.h>

#include <vector>

#include "history_core.h"

using namespace hist;

void setUp() {}
void tearDown() {}

// ---------------------------------------------------------------- ring buffer

static void test_ring_fills_and_overwrites_oldest() {
  Ring<int, 3> r;
  TEST_ASSERT_TRUE(r.empty());
  r.push(1);
  r.push(2);
  TEST_ASSERT_EQUAL(2, r.size());
  TEST_ASSERT_EQUAL(1, r[0]);
  TEST_ASSERT_EQUAL(2, r.back());
  r.push(3);
  r.push(4);  // overwrites 1
  r.push(5);  // overwrites 2
  TEST_ASSERT_EQUAL(3, r.size());
  TEST_ASSERT_EQUAL(3, r[0]);
  TEST_ASSERT_EQUAL(4, r[1]);
  TEST_ASSERT_EQUAL(5, r[2]);
  TEST_ASSERT_EQUAL(5, r.back());
  r.clear();
  TEST_ASSERT_TRUE(r.empty());
  r.push(7);
  TEST_ASSERT_EQUAL(7, r[0]);
}

static void test_upper_bound() {
  Ring<Record, 5> r;
  for (uint32_t ts : {100u, 160u, 220u, 280u, 340u, 400u}) {  // 100 falls out
    Record rec = {};
    rec.ts = ts;
    r.push(rec);
  }
  TEST_ASSERT_EQUAL(0, upperBound(r, 0));
  TEST_ASSERT_EQUAL(0, upperBound(r, 159));
  TEST_ASSERT_EQUAL(1, upperBound(r, 160));  // strictly greater
  TEST_ASSERT_EQUAL(2, upperBound(r, 250));
  TEST_ASSERT_EQUAL(5, upperBound(r, 400));
  TEST_ASSERT_EQUAL(5, upperBound(r, 9999));
}

// ---------------------------------------------------------------- accumulator

static void test_accumulator_means_and_rounding() {
  Accumulator a;
  TEST_ASSERT_TRUE(a.empty());
  a.addAir(800, 21.004f, 40.0f);
  a.addAir(801, 21.016f, 41.0f);
  a.addProbe(0, -5.5f);
  a.addProbe(0, -5.0f);
  TEST_ASSERT_FALSE(a.empty());
  const Record r = a.make(1800000000);
  TEST_ASSERT_EQUAL_UINT32(1800000000, r.ts);
  TEST_ASSERT_EQUAL_UINT16(801, r.co2);  // 800.5 rounds half up
  TEST_ASSERT_EQUAL_INT16(2101, r.tempX100);
  TEST_ASSERT_EQUAL_UINT16(4050, r.rhX100);
  TEST_ASSERT_EQUAL_INT16(-525, r.probeX100[0]);
  TEST_ASSERT_EQUAL_INT16(NO_I16, r.probeX100[1]);  // no samples
  a.reset();
  TEST_ASSERT_TRUE(a.empty());
}

static void test_accumulator_ignores_invalid_samples() {
  Accumulator a;
  a.addAir(NO_CO2, 20.0f, 40.0f);  // CO2 0 = no measurement
  a.addAir(600, NAN, 40.0f);
  a.addProbe(0, NAN);
  a.addProbe(MAX_PROBES, 20.0f);  // no such socket
  TEST_ASSERT_TRUE(a.empty());
  const Record r = a.make(1);
  TEST_ASSERT_EQUAL_UINT16(NO_CO2, r.co2);
  TEST_ASSERT_EQUAL_INT16(NO_I16, r.tempX100);
  TEST_ASSERT_EQUAL_UINT16(NO_U16, r.rhX100);
}

static void test_fixed_point_conversion() {
  TEST_ASSERT_EQUAL_INT16(NO_I16, fToX100(NAN));
  TEST_ASSERT_EQUAL_INT16(-1013, fToX100(-10.125f));
  TEST_ASSERT_EQUAL_INT16(12500, fToX100(125.0f));
  TEST_ASSERT_EQUAL_INT16(NO_I16, fToX100(400.0f));   // does not fit
  TEST_ASSERT_EQUAL_INT16(NO_I16, fToX100(-400.0f));  // would collide with the marker
  TEST_ASSERT_TRUE(isnan(x100ToF(NO_I16)));
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 21.37f, x100ToF(2137));
}

// ---------------------------------------------------------------- rebase after NTP

static void test_rebase_converts_only_relative_timestamps() {
  Record recs[3] = {};
  recs[0].ts = 60;          // 60 s after boot
  recs[1].ts = 120;
  recs[2].ts = 1800000000;  // already Unix time
  // clock set when uptime was 130 s and Unix time 1800000130 -> offset 1800000000
  const size_t n = rebase(recs, 3, 1800000130LL - 130);
  TEST_ASSERT_EQUAL(2, n);
  TEST_ASSERT_EQUAL_UINT32(1800000060, recs[0].ts);
  TEST_ASSERT_EQUAL_UINT32(1800000120, recs[1].ts);
  TEST_ASSERT_EQUAL_UINT32(1800000000, recs[2].ts);
  TEST_ASSERT_FALSE(isRelative(recs[0].ts));
}

// ---------------------------------------------------------------- decimation

static std::vector<Point> g_points;
static void collect(void *, const Point &p) { g_points.push_back(p); }

static Record rec(uint32_t ts, uint16_t co2, int16_t t = NO_I16, int16_t p0 = NO_I16) {
  Record r;
  r.ts = ts;
  r.co2 = co2;
  r.tempX100 = t;
  r.rhX100 = NO_U16;
  for (uint8_t i = 0; i < MAX_PROBES; i++) r.probeX100[i] = NO_I16;
  r.probeX100[0] = p0;
  return r;
}

static void test_decimator_buckets_and_gaps() {
  g_points.clear();
  // from = 1000, step 120: buckets (1000,1120], (1120,1240], (1240,1360], ...
  Decimator d(1000, 1600, 120, collect, nullptr);
  d.add(rec(1000, 999));        // == from: outside
  d.add(rec(1060, 600, 2000));  // bucket 0
  d.add(rec(1120, 700, 2200));  // bucket 0 (end inclusive)
  d.add(rec(1180, 800));        // bucket 1
  // bucket 2 empty -> no point (gap)
  d.add(rec(1400, NO_CO2, NO_I16, 1550));  // bucket 3, probe only
  d.add(rec(1700, 999));        // > to: outside
  d.finish();
  TEST_ASSERT_EQUAL(3, g_points.size());
  TEST_ASSERT_EQUAL_UINT32(1000, g_points[0].ts);
  TEST_ASSERT_FLOAT_WITHIN(1e-3f, 650.0f, g_points[0].co2);
  TEST_ASSERT_FLOAT_WITHIN(1e-3f, 21.0f, g_points[0].temp);
  TEST_ASSERT_TRUE(isnan(g_points[0].rh));
  TEST_ASSERT_EQUAL_UINT32(1120, g_points[1].ts);
  TEST_ASSERT_TRUE(isnan(g_points[1].temp));
  TEST_ASSERT_EQUAL_UINT32(1360, g_points[2].ts);
  TEST_ASSERT_TRUE(isnan(g_points[2].co2));
  TEST_ASSERT_FLOAT_WITHIN(1e-3f, 15.5f, g_points[2].probe[0]);
}

static void test_step_and_aligned_buckets() {
  TEST_ASSERT_EQUAL_UINT32(60, stepFor(3600, 600));      // never below one record
  TEST_ASSERT_EQUAL_UINT32(144, stepFor(86400, 600));
  TEST_ASSERT_EQUAL_UINT32(4320, stepFor(2592000, 600));
  TEST_ASSERT_EQUAL_UINT32(87, stepFor(86400, 1000));    // rounds up
  TEST_ASSERT_EQUAL_UINT32(86400, stepFor(86400, 0));     // 0 points treated as 1
  // buckets do not move between requests made a few seconds apart
  const uint32_t s = stepFor(86400, 600);
  TEST_ASSERT_EQUAL_UINT32(alignedFrom(1800000000, 86400, s), alignedFrom(1800000005, 86400, s));
  TEST_ASSERT_EQUAL_UINT32(0, alignedFrom(1800000000, 86400, s) % s);
}

// ---------------------------------------------------------------- dates

static void test_dates() {
  TEST_ASSERT_EQUAL_UINT32(19700101, yyyymmdd(0));
  TEST_ASSERT_EQUAL_UINT32(20261208, yyyymmdd(1796774399));  // 2026-12-08 23:59:59 UTC
  TEST_ASSERT_EQUAL_UINT32(20261209, yyyymmdd(1796774400));
  TEST_ASSERT_EQUAL_UINT32(1796774400, dayStart(20261209));
  TEST_ASSERT_EQUAL_UINT32(20280229, yyyymmdd(dayStart(20280229) + 43200));  // leap day
  TEST_ASSERT_EQUAL_UINT32(20280301, yyyymmdd(dayStart(20280229) + 86400));
  TEST_ASSERT_EQUAL_UINT32(0, dayStart(20261332));  // invalid month
  TEST_ASSERT_EQUAL_UINT32(0, dayStart(19691231));
  for (uint32_t ymd : {20240101u, 20241231u, 20300615u}) TEST_ASSERT_EQUAL_UINT32(ymd, yyyymmdd(dayStart(ymd)));
}

// ---------------------------------------------------------------- file header

static void test_file_header() {
  const uint64_t roms[MAX_PROBES] = {0x28faffd6a1230676ULL};
  FileHeader h;
  initHeader(h, roms);
  TEST_ASSERT_TRUE(headerValid(h));
  TEST_ASSERT_EQUAL(24, sizeof(FileHeader));
  TEST_ASSERT_EQUAL(14, sizeof(Record));
  TEST_ASSERT_TRUE(h.roms[0] == 0x28faffd6a1230676ULL);
  h.recordSize = 12;  // file written by a build with another record layout
  TEST_ASSERT_FALSE(headerValid(h));
  initHeader(h, roms);
  h.magic[0] = 'X';
  TEST_ASSERT_FALSE(headerValid(h));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_ring_fills_and_overwrites_oldest);
  RUN_TEST(test_upper_bound);
  RUN_TEST(test_accumulator_means_and_rounding);
  RUN_TEST(test_accumulator_ignores_invalid_samples);
  RUN_TEST(test_fixed_point_conversion);
  RUN_TEST(test_rebase_converts_only_relative_timestamps);
  RUN_TEST(test_decimator_buckets_and_gaps);
  RUN_TEST(test_step_and_aligned_buckets);
  RUN_TEST(test_dates);
  RUN_TEST(test_file_header);
  return UNITY_END();
}
