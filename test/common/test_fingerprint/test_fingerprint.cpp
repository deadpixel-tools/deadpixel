// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// "What changed": the pure fingerprint rules (security ranking, what counts
// as a change, the 3-in-a-row filter, the plain-English notes).
// Runs on the PC (pio test -e native) and on the board.

#include <string.h>
#include <unity.h>

#include "core/recon/fingerprint.cpp"

using namespace fp;

namespace {

Fingerprint fpOf(uint8_t sec, bool pmfReq = false, bool wps = false, uint8_t ch = 6, const char* cc = "GB") {
  return make(sec, pmfReq, pmfReq, wps, ch, cc);
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_record_is_8_bytes_and_valid() {
  TEST_ASSERT_EQUAL(8, sizeof(Fingerprint));
  Fingerprint f = fpOf(kWpa2);
  TEST_ASSERT_TRUE(valid(f));
  TEST_ASSERT_EQUAL(kVersion, f.version);
  Fingerprint empty{};
  TEST_ASSERT_FALSE(valid(empty));
}

void test_rank_uses_the_weakest_way_in() {
  TEST_ASSERT_EQUAL(0, secRank(kOpen));
  TEST_ASSERT_EQUAL(1, secRank(kWep));
  TEST_ASSERT_EQUAL(1, secRank(kOwe));
  TEST_ASSERT_EQUAL(2, secRank(kWpa));
  TEST_ASSERT_EQUAL(2, secRank(kWpa | kWpa2));  // WPA/WPA2 mixed = WPA
  TEST_ASSERT_EQUAL(3, secRank(kWpa2));
  TEST_ASSERT_EQUAL(3, secRank(kWpa2 | kEnterprise));
  TEST_ASSERT_EQUAL(4, secRank(kWpa2 | kWpa3));
  TEST_ASSERT_EQUAL(5, secRank(kWpa3));
}

void test_security_down_and_up() {
  TEST_ASSERT_EQUAL(kSecDown, compare(fpOf(kWpa3), fpOf(kWpa2 | kWpa3)));
  TEST_ASSERT_EQUAL(kSecDown, compare(fpOf(kWpa2), fpOf(kWpa)));
  TEST_ASSERT_EQUAL(kSecDown, compare(fpOf(kWpa2), fpOf(kWep)));
  TEST_ASSERT_EQUAL(kSecDown, compare(fpOf(kWpa2), fpOf(kOpen)));
  TEST_ASSERT_EQUAL(kSecUp, compare(fpOf(kWpa2), fpOf(kWpa2 | kWpa3)));
  TEST_ASSERT_EQUAL(0, compare(fpOf(kWpa2), fpOf(kWpa2)));
}

void test_pmf_and_enterprise_changes_at_same_rank() {
  TEST_ASSERT_EQUAL(kSecDown, compare(fpOf(kWpa3, true), fpOf(kWpa3, false)));
  TEST_ASSERT_EQUAL(kSecUp, compare(fpOf(kWpa2, false), fpOf(kWpa2, true)));
  TEST_ASSERT_EQUAL(kSecDown, compare(fpOf(kWpa2 | kEnterprise), fpOf(kWpa2)));
  TEST_ASSERT_EQUAL(kSecUp, compare(fpOf(kWpa2), fpOf(kWpa2 | kEnterprise)));
}

void test_pmf_is_ignored_without_rsn() {
  // The device table keeps old PMF bits; an open network has no PMF.
  Fingerprint f = make(kOpen, true, true, false, 6, "GB");
  TEST_ASSERT_FALSE(f.flags & kPmfRequired);
  // ...so WPA3+PMF -> open is one change (security), not a PMF note.
  TEST_ASSERT_EQUAL(kSecDown, compare(fpOf(kWpa3, true), f));
}

void test_wps_only_off_to_on() {
  TEST_ASSERT_EQUAL(kWpsOn, compare(fpOf(kWpa2, false, false), fpOf(kWpa2, false, true)));
  TEST_ASSERT_EQUAL(0, compare(fpOf(kWpa2, false, true), fpOf(kWpa2, false, false)));
}

void test_channel_and_country() {
  TEST_ASSERT_EQUAL(kChannel, compare(fpOf(kWpa2, false, false, 6), fpOf(kWpa2, false, false, 11)));
  TEST_ASSERT_EQUAL(kCountry, compare(fpOf(kWpa2, false, false, 6, "GB"), fpOf(kWpa2, false, false, 6, "US")));
  // Unknown on either side is not a change.
  TEST_ASSERT_EQUAL(0, compare(fpOf(kWpa2, false, false, 0), fpOf(kWpa2, false, false, 11)));
  TEST_ASSERT_EQUAL(0, compare(fpOf(kWpa2, false, false, 6, ""), fpOf(kWpa2, false, false, 6, "US")));
  // Several at once.
  TEST_ASSERT_EQUAL(kSecDown | kWpsOn | kChannel,
                    compare(fpOf(kWpa3, true, false, 1), fpOf(kWpa2, false, true, 6)));
}

void test_invalid_never_compares() {
  Fingerprint none{};
  TEST_ASSERT_EQUAL(0, compare(none, fpOf(kOpen)));
  TEST_ASSERT_EQUAL(0, compare(fpOf(kWpa3), none));
}

void test_three_in_a_row() {
  Streak s{};
  const Fingerprint a = fpOf(kWpa3), b = fpOf(kWpa2);
  TEST_ASSERT_FALSE(feed(s, b, 3));
  TEST_ASSERT_FALSE(feed(s, b, 3));
  TEST_ASSERT_FALSE(feed(s, a, 3));  // one odd frame resets the count
  TEST_ASSERT_FALSE(feed(s, b, 3));
  TEST_ASSERT_FALSE(feed(s, b, 3));
  TEST_ASSERT_TRUE(feed(s, b, 3));   // third in a row
  TEST_ASSERT_FALSE(feed(s, b, 3));  // then quiet, though still the same
  TEST_ASSERT_EQUAL(4, s.n);
  for (int i = 0; i < 300; ++i) feed(s, b, 3);
  TEST_ASSERT_EQUAL(255, s.n);  // never wraps back to "new"
}

void test_labels_and_notes() {
  char s[64];
  secLabel(kWpa2 | kWpa3, s, sizeof(s));
  TEST_ASSERT_EQUAL_STRING("WPA2/WPA3", s);
  secLabel(kWpa2 | kEnterprise, s, sizeof(s));
  TEST_ASSERT_EQUAL_STRING("WPA2 Enterprise", s);
  secLabel(kOpen, s, sizeof(s));
  TEST_ASSERT_EQUAL_STRING("open", s);

  char note[128];
  describe(kSecDown, fpOf(kWpa3), fpOf(kWpa2), note, sizeof(note));
  TEST_ASSERT_EQUAL_STRING("security dropped from WPA3 to WPA2", note);
  describe(kSecDown, fpOf(kWpa3, true), fpOf(kWpa3, false), note, sizeof(note));
  TEST_ASSERT_NOT_NULL(strstr(note, "no longer required"));
  describe(kChannel, fpOf(kWpa2, false, false, 6), fpOf(kWpa2, false, false, 11), note, sizeof(note));
  TEST_ASSERT_NOT_NULL(strstr(note, "from channel 6 to 11"));
  describe(kCountry, fpOf(kWpa2, false, false, 6, "GB"), fpOf(kWpa2, false, false, 6, "US"), note, sizeof(note));
  TEST_ASSERT_EQUAL_STRING("country code changed from GB to US", note);
  // Notes fit the alert's 128-byte note.
  describe(kSecDown, fpOf(kWpa2 | kEnterprise), fpOf(kWpa2), note, sizeof(note));
  TEST_ASSERT_TRUE(strlen(note) < 128);
}

#ifdef ARDUINO
#include <Arduino.h>
void setup() {
  delay(2000);
#else
int main() {
#endif
  UNITY_BEGIN();
  RUN_TEST(test_record_is_8_bytes_and_valid);
  RUN_TEST(test_rank_uses_the_weakest_way_in);
  RUN_TEST(test_security_down_and_up);
  RUN_TEST(test_pmf_and_enterprise_changes_at_same_rank);
  RUN_TEST(test_pmf_is_ignored_without_rsn);
  RUN_TEST(test_wps_only_off_to_on);
  RUN_TEST(test_channel_and_country);
  RUN_TEST(test_invalid_never_compares);
  RUN_TEST(test_three_in_a_row);
  RUN_TEST(test_labels_and_notes);
#ifdef ARDUINO
  UNITY_END();
}
void loop() {}
#else
  return UNITY_END();
}
#endif
