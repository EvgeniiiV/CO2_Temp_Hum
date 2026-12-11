// Calibration rules: stability statistics, readiness decision, input validation.

#include <unity.h>

#include "calib_core.h"

using namespace calib;

void setUp() {}
void tearDown() {}

static void test_stats() {
  const uint16_t v[] = {2, 4, 4, 4, 5, 5, 7, 9};  // textbook: mean 5, population std 2
  const Stats s = stats(v, 8);
  TEST_ASSERT_EQUAL(8, s.n);
  TEST_ASSERT_FLOAT_WITHIN(1e-5f, 5.0f, s.mean);
  TEST_ASSERT_FLOAT_WITHIN(1e-5f, 2.0f, s.std);

  const uint16_t flat[] = {1045, 1045, 1045};
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, stats(flat, 3).std);

  TEST_ASSERT_EQUAL(0, stats(v, 0).n);
  TEST_ASSERT_EQUAL(0, stats(nullptr, 5).n);
}

static void test_stats_large_values_keep_precision() {
  uint16_t v[120];
  for (int i = 0; i < 120; i++) v[i] = (uint16_t)(1999 + (i % 2) * 2);  // 1999 / 2001
  const Stats s = stats(v, 120);
  TEST_ASSERT_FLOAT_WITHIN(1e-3f, 2000.0f, s.mean);
  TEST_ASSERT_FLOAT_WITHIN(1e-3f, 1.0f, s.std);
}

static Stats mk(uint16_t n, float stdv) {
  Stats s;
  s.n = n;
  s.mean = 420;
  s.std = stdv;
  return s;
}

static void test_readiness_order_and_limits() {
  const uint32_t w = 300;  // 5 min -> 60 samples expected, 48 required
  TEST_ASSERT_EQUAL(48, minSamples(w));
  TEST_ASSERT_EQUAL(Block::None, readiness(true, false, 300, mk(60, 15.0f), w, 15));
  TEST_ASSERT_EQUAL(Block::Unstable, readiness(true, false, 300, mk(60, 15.01f), w, 15));
  TEST_ASSERT_EQUAL(Block::FewSamples, readiness(true, false, 300, mk(47, 1.0f), w, 15));
  TEST_ASSERT_EQUAL(Block::Run, readiness(true, false, 299, mk(60, 1.0f), w, 15));
  TEST_ASSERT_EQUAL(Block::Sensor, readiness(false, false, 999, mk(60, 1.0f), w, 15));
  TEST_ASSERT_EQUAL(Block::Busy, readiness(false, true, 0, mk(0, 0), w, 15));  // busy wins
  // a single sample has std 0 but says nothing about stability
  TEST_ASSERT_EQUAL(Block::FewSamples, readiness(true, false, 600, mk(1, 0.0f), 2 * 60, 15));
  TEST_ASSERT_EQUAL_STRING("unstable", blockName(Block::Unstable));
  TEST_ASSERT_EQUAL_STRING("none", blockName(Block::None));
}

static void test_validation() {
  TEST_ASSERT_FALSE(validTarget(349));
  TEST_ASSERT_TRUE(validTarget(350));
  TEST_ASSERT_TRUE(validTarget(420));
  TEST_ASSERT_TRUE(validTarget(2000));
  TEST_ASSERT_FALSE(validTarget(2001));
  TEST_ASSERT_FALSE(validTarget(-420));
  TEST_ASSERT_FALSE(validWindow(1));
  TEST_ASSERT_TRUE(validWindow(2));
  TEST_ASSERT_TRUE(validWindow(10));
  TEST_ASSERT_FALSE(validWindow(11));
  TEST_ASSERT_FALSE(validMaxStd(2));
  TEST_ASSERT_TRUE(validMaxStd(15));
  TEST_ASSERT_FALSE(validMaxStd(51));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_stats);
  RUN_TEST(test_stats_large_values_keep_precision);
  RUN_TEST(test_readiness_order_and_limits);
  RUN_TEST(test_validation);
  return UNITY_END();
}
