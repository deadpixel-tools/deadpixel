// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// core/history/hist_rec.h: record layout, names and slots of saved history.
// Runs on the PC (pio test -e native) and on the board (pio test -e devicetest).

#include <string.h>
#include <unity.h>

#include "core/history/hist_rec.h"

void setUp() {}
void tearDown() {}

void test_zeroed_slot_means_not_written() {
  TEST_ASSERT_EQUAL_INT(-1, hist::slotIndex(0, 1));
  TEST_ASSERT_EQUAL_INT(-1, hist::slotIndex(0, 15));
}

void test_slot_round_trip() {
  for (uint8_t gen = 1; gen <= 15; ++gen) {
    TEST_ASSERT_EQUAL_INT(0, hist::slotIndex(hist::makeSlot(gen, 0), gen));
    TEST_ASSERT_EQUAL_INT(1234, hist::slotIndex(hist::makeSlot(gen, 1234), gen));
    TEST_ASSERT_EQUAL_INT(hist::kMaxRecords - 1, hist::slotIndex(hist::makeSlot(gen, hist::kMaxRecords - 1), gen));
  }
}

void test_slot_from_old_session_is_not_written() {
  const uint16_t s = hist::makeSlot(3, 10);
  TEST_ASSERT_EQUAL_INT(-1, hist::slotIndex(s, 4));
  TEST_ASSERT_EQUAL_INT(10, hist::slotIndex(s, 3));
}

void test_generation_wraps_and_skips_zero() {
  TEST_ASSERT_EQUAL_UINT8(2, hist::nextGen(1));
  TEST_ASSERT_EQUAL_UINT8(1, hist::nextGen(15));
}

void test_long_name_is_cut_and_ended() {
  hist::Rec r;
  memset(&r, 0xAA, sizeof(r));
  hist::setName(r, "A network name that is much longer than thirty-six bytes");
  TEST_ASSERT_EQUAL_UINT8(0, r.name[hist::kNameLen - 1]);
  TEST_ASSERT_EQUAL_size_t(hist::kNameLen - 1, strlen(r.name));
  hist::setName(r, nullptr);
  TEST_ASSERT_EQUAL_STRING("", r.name);
}

void test_header_check() {
  hist::Header h;
  hist::initHeader(h);
  TEST_ASSERT_TRUE(hist::headerOk(h));
  h.recSize = 32;
  TEST_ASSERT_FALSE(hist::headerOk(h));
  hist::initHeader(h);
  h.magic[0] = 'X';
  TEST_ASSERT_FALSE(hist::headerOk(h));
}

void test_count_clips() {
  TEST_ASSERT_EQUAL_UINT16(65535, hist::clip16(100000));
  TEST_ASSERT_EQUAL_UINT16(42, hist::clip16(42));
}

int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_zeroed_slot_means_not_written);
  RUN_TEST(test_slot_round_trip);
  RUN_TEST(test_slot_from_old_session_is_not_written);
  RUN_TEST(test_generation_wraps_and_skips_zero);
  RUN_TEST(test_long_name_is_cut_and_ended);
  RUN_TEST(test_header_check);
  RUN_TEST(test_count_clips);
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
