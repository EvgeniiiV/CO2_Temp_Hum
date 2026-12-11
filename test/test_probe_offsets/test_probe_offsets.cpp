// Probe offsets bound to the probe's ROM code: a probe keeps its offset in any socket.

#include <unity.h>

#include "probe_offsets.h"

using namespace probe_offsets;

void setUp() {}
void tearDown() {}

static const uint64_t LEFT = 0x28faffd6a1230676ULL;
static const uint64_t RIGHT = 0x284beae7a123062fULL;

static void test_unknown_probe_has_no_offset() {
  Table t;
  TEST_ASSERT_EQUAL_FLOAT(0.0f, lookup(t, LEFT));
  TEST_ASSERT_FALSE(contains(t, LEFT));
  TEST_ASSERT_FALSE(set(t, 0, 1.0f));  // no probe in the socket: nothing to bind to
  TEST_ASSERT_EQUAL(0, t.n);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, lookup(t, 0));
}

static void test_offsets_follow_probes_when_swapped() {
  Table t;
  TEST_ASSERT_TRUE(set(t, LEFT, 0.25f));
  TEST_ASSERT_TRUE(set(t, RIGHT, -0.4f));
  // whichever socket each probe is found in, it brings its own value
  TEST_ASSERT_EQUAL_FLOAT(0.25f, lookup(t, LEFT));
  TEST_ASSERT_EQUAL_FLOAT(-0.4f, lookup(t, RIGHT));
}

static void test_update_and_forget() {
  Table t;
  set(t, LEFT, 0.25f);
  set(t, RIGHT, -0.4f);
  TEST_ASSERT_TRUE(set(t, LEFT, 0.3f));  // update moves it to the front
  TEST_ASSERT_EQUAL(2, t.n);
  TEST_ASSERT_TRUE(t.e[0].rom == LEFT);
  TEST_ASSERT_EQUAL_FLOAT(0.3f, lookup(t, LEFT));
  TEST_ASSERT_FALSE(set(t, LEFT, 0.3f));  // same value at the front: no change, no NVS write
  TEST_ASSERT_TRUE(set(t, RIGHT, 0.0f));  // offset 0 = nothing to remember
  TEST_ASSERT_FALSE(contains(t, RIGHT));
  TEST_ASSERT_EQUAL(1, t.n);
  TEST_ASSERT_FALSE(set(t, RIGHT, 0.0f));  // already forgotten
}

static void test_capacity_drops_least_recently_set() {
  Table t;
  for (uint64_t i = 1; i <= CAPACITY; i++) set(t, 0x2800000000000000ULL + i, (float)i / 10);
  TEST_ASSERT_EQUAL(CAPACITY, t.n);
  set(t, 0x2800000000000001ULL, 0.15f);  // refresh the oldest one
  set(t, LEFT, 1.0f);                     // full: the least recently set (no. 2) goes
  TEST_ASSERT_EQUAL(CAPACITY, t.n);
  TEST_ASSERT_TRUE(contains(t, LEFT));
  TEST_ASSERT_TRUE(contains(t, 0x2800000000000001ULL));
  TEST_ASSERT_FALSE(contains(t, 0x2800000000000002ULL));
  TEST_ASSERT_EQUAL_FLOAT(0.3f, lookup(t, 0x2800000000000003ULL));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_unknown_probe_has_no_offset);
  RUN_TEST(test_offsets_follow_probes_when_swapped);
  RUN_TEST(test_update_and_forget);
  RUN_TEST(test_capacity_drops_least_recently_set);
  return UNITY_END();
}
