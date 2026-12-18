// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// core/wallclock: the phone's time turned into dates for saved data.
// Runs on the PC (pio test -e native) and on the board (pio test -e devicetest).

#include <unity.h>

#include "core/wallclock.cpp"

void setUp() { wallclock::reset(); }
void tearDown() {}

void test_not_synced_gives_zero() {
  TEST_ASSERT_FALSE(wallclock::synced());
  TEST_ASSERT_EQUAL_UINT32(0, wallclock::epochAt(12345));
  TEST_ASSERT_EQUAL_INT16(0, wallclock::tzMinutes());
}

void test_set_then_convert_earlier_and_later_times() {
  const uint32_t t = 1797177600UL;  // 2026-12-13 16:00 UTC
  TEST_ASSERT_TRUE(wallclock::set(t, 60, 100000));  // phone read at millis 100 s
  TEST_ASSERT_TRUE(wallclock::synced());
  TEST_ASSERT_EQUAL_UINT32(t, wallclock::epochAt(100000));
  TEST_ASSERT_EQUAL_UINT32(t - 40, wallclock::epochAt(60000));   // seen before the sync
  TEST_ASSERT_EQUAL_UINT32(t + 3600, wallclock::epochAt(3700000));
  TEST_ASSERT_EQUAL_INT16(60, wallclock::tzMinutes());
}

void test_bad_epoch_is_refused_and_keeps_old_time() {
  TEST_ASSERT_FALSE(wallclock::set(0, 0, 0));            // dead phone clock: 1970
  TEST_ASSERT_FALSE(wallclock::synced());
  TEST_ASSERT_TRUE(wallclock::set(1797177600UL, 0, 0));
  TEST_ASSERT_FALSE(wallclock::set(4200000000UL, 0, 0));  // after 2100
  TEST_ASSERT_EQUAL_UINT32(1797177600UL, wallclock::epochAt(0));
}

void test_silly_timezone_becomes_utc() {
  TEST_ASSERT_TRUE(wallclock::set(1797177600UL, 2000, 0));
  TEST_ASSERT_EQUAL_INT16(0, wallclock::tzMinutes());
  TEST_ASSERT_TRUE(wallclock::set(1797177600UL, -300, 0));  // New York
  TEST_ASSERT_EQUAL_INT16(-300, wallclock::tzMinutes());
}

int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_not_synced_gives_zero);
  RUN_TEST(test_set_then_convert_earlier_and_later_times);
  RUN_TEST(test_bad_epoch_is_refused_and_keeps_old_time);
  RUN_TEST(test_silly_timezone_becomes_utc);
  return UNITY_END();
}

#ifdef ARDUINO
#include <Arduino.h>
void setup() {
  delay(2000);
  runAll();
}
void loop() {}
#else
int main() { return runAll(); }
#endif
