// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// Network Check-up, Part A: the over-the-air report card rules
// (core/net/checkup_rules.*). One row per check, worst-first grading, and
// F only for networks with no real protection.
// Runs on the PC (pio test -e native) and on the board (pio test -e devicetest).

#include <string.h>
#include <unity.h>

#include <initializer_list>

#include "core/net/checkup_rules.cpp"

namespace {

using chk::AirInput;
using chk::Row;
using chk::Sec;

// A well set-up home network: WPA2 (AES), WPS off, good signal, quiet
// channel, no alerts.
AirInput good() {
  AirInput in;
  in.sec = Sec::Wpa2;
  in.rssi = -55;
  in.neighbours = 2;
  return in;
}

struct Report {
  Row rows[chk::kMaxRows];
  size_t n;
};

Report run(const AirInput& in) {
  Report r{};
  r.n = chk::airCheck(in, r.rows, chk::kMaxRows);
  return r;
}

const Row* rowFor(const Report& r, chk::Check c) {
  for (size_t i = 0; i < r.n; ++i) {
    if (r.rows[i].check == c) return &r.rows[i];
  }
  return nullptr;
}

const char* keyFor(const AirInput& in, chk::Check c) {
  const Report r = run(in);
  const Row* row = rowFor(r, c);
  return row ? row->key : "";
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_good_network_gets_A_with_one_row_per_check() {
  const Report r = run(good());
  TEST_ASSERT_EQUAL_UINT(5, r.n);
  for (size_t i = 0; i < r.n; ++i) TEST_ASSERT_EQUAL_UINT8(chk::kOk, r.rows[i].sev);
  TEST_ASSERT_EQUAL_CHAR('A', chk::grade(r.rows, r.n));
  TEST_ASSERT_EQUAL_STRING("chk_enc_ok", keyFor(good(), chk::Check::Encryption));
}

void test_open_and_wep_get_F() {
  AirInput in = good();
  in.sec = Sec::Open;
  Report r = run(in);
  TEST_ASSERT_EQUAL_STRING("chk_open", rowFor(r, chk::Check::Encryption)->key);
  TEST_ASSERT_EQUAL_CHAR('F', chk::grade(r.rows, r.n));
  in.sec = Sec::Wep;
  r = run(in);
  TEST_ASSERT_EQUAL_STRING("chk_wep", rowFor(r, chk::Check::Encryption)->key);
  TEST_ASSERT_EQUAL_CHAR('F', chk::grade(r.rows, r.n));
}

void test_old_encryption() {
  AirInput in = good();
  in.sec = Sec::Wpa;
  TEST_ASSERT_EQUAL_STRING("chk_wpa1", keyFor(in, chk::Check::Encryption));
  in.sec = Sec::WpaWpa2;
  TEST_ASSERT_EQUAL_STRING("chk_mixed", keyFor(in, chk::Check::Encryption));
  Report r = run(in);
  TEST_ASSERT_EQUAL_CHAR('B', chk::grade(r.rows, r.n));
  // Modern mode, but TKIP still allowed next to AES.
  in.sec = Sec::Wpa2;
  in.tkip = true;
  TEST_ASSERT_EQUAL_STRING("chk_tkip", keyFor(in, chk::Check::Encryption));
  r = run(in);
  TEST_ASSERT_EQUAL_CHAR('C', chk::grade(r.rows, r.n));
}

void test_modern_modes_pass() {
  for (Sec s : {Sec::Wpa2, Sec::Wpa2Wpa3, Sec::Wpa3, Sec::Enterprise}) {
    AirInput in = good();
    in.sec = s;
    TEST_ASSERT_EQUAL_STRING("chk_enc_ok", keyFor(in, chk::Check::Encryption));
  }
  AirInput in = good();
  in.sec = Sec::Owe;
  TEST_ASSERT_EQUAL_STRING("chk_owe", keyFor(in, chk::Check::Encryption));
  in.sec = Sec::Unknown;
  TEST_ASSERT_EQUAL_STRING("chk_enc_unknown", keyFor(in, chk::Check::Encryption));
}

void test_wps_only_matters_with_a_password() {
  AirInput in = good();
  in.wps = true;
  Report r = run(in);
  TEST_ASSERT_EQUAL_STRING("chk_wps", rowFor(r, chk::Check::Wps)->key);
  TEST_ASSERT_EQUAL_CHAR('C', chk::grade(r.rows, r.n));
  in.sec = Sec::Owe;  // nothing to give away
  TEST_ASSERT_EQUAL_STRING("chk_wps_off", keyFor(in, chk::Check::Wps));
}

void test_signal_threshold() {
  AirInput in = good();
  in.rssi = chk::kWeakRssi;  // exactly at the line: still fine
  TEST_ASSERT_EQUAL_STRING("chk_signal_ok", keyFor(in, chk::Check::Signal));
  in.rssi = chk::kWeakRssi - 1;
  TEST_ASSERT_EQUAL_STRING("chk_weak", keyFor(in, chk::Check::Signal));
}

void test_channel_crowding_and_no_scan() {
  AirInput in = good();
  in.neighbours = -1;
  Report r = run(in);
  TEST_ASSERT_EQUAL_STRING("chk_noscan", rowFor(r, chk::Check::Channel)->key);
  TEST_ASSERT_EQUAL_CHAR('A', chk::grade(r.rows, r.n));  // info only
  in.neighbours = chk::kCrowded - 1;
  TEST_ASSERT_EQUAL_STRING("chk_channel_ok", keyFor(in, chk::Check::Channel));
  in.neighbours = chk::kCrowded;
  TEST_ASSERT_EQUAL_STRING("chk_crowded", keyFor(in, chk::Check::Channel));
}

void test_lookalike_is_high() {
  AirInput in = good();
  in.lookalikes = 1;
  Report r = run(in);
  TEST_ASSERT_EQUAL_STRING("chk_lookalike", rowFor(r, chk::Check::Lookalike)->key);
  TEST_ASSERT_EQUAL_UINT8(chk::kHigh, chk::worst(r.rows, r.n));
  TEST_ASSERT_EQUAL_CHAR('D', chk::grade(r.rows, r.n));
}

void test_small_output_buffer_is_respected() {
  Row rows[2];
  TEST_ASSERT_EQUAL_UINT(2, chk::airCheck(good(), rows, 2));
  TEST_ASSERT_EQUAL_UINT(0, chk::airCheck(good(), rows, 0));
  TEST_ASSERT_EQUAL_CHAR('A', chk::grade(rows, 0));
}

void test_every_key_has_a_title_and_names_are_set() {
  AirInput variants[6];
  for (AirInput& v : variants) v = good();
  variants[1].sec = Sec::Open;
  variants[1].neighbours = -1;
  variants[2].sec = Sec::Wpa;
  variants[2].wps = true;
  variants[2].rssi = -90;
  variants[3].neighbours = 20;
  variants[3].lookalikes = 3;
  variants[4].sec = Sec::Owe;
  variants[5].sec = Sec::Unknown;
  for (const AirInput& v : variants) {
    const Report r = run(v);
    for (size_t i = 0; i < r.n; ++i) {
      // A key without a title would come back as the key itself.
      TEST_ASSERT_TRUE(strcmp(chk::title(r.rows[i].key), r.rows[i].key) != 0);
      TEST_ASSERT_TRUE(strlen(chk::sevName(r.rows[i].sev)) > 0);
      TEST_ASSERT_TRUE(strcmp(chk::checkName(r.rows[i].check), "other") != 0);
    }
  }
  TEST_ASSERT_EQUAL_STRING("", chk::title(nullptr));
}

void test_channel_overlap() {
  TEST_ASSERT_TRUE(chk::overlaps(6, 6));
  TEST_ASSERT_TRUE(chk::overlaps(6, 2));
  TEST_ASSERT_TRUE(chk::overlaps(6, 10));
  TEST_ASSERT_FALSE(chk::overlaps(1, 6));
  TEST_ASSERT_FALSE(chk::overlaps(6, 11));
  TEST_ASSERT_FALSE(chk::overlaps(1, 13));
}

constexpr uint32_t ip(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  return (uint32_t(a) << 24) | (uint32_t(b) << 16) | (uint32_t(c) << 8) | d;
}

void test_sweep_range_home_network() {
  chk::SweepRange r;
  TEST_ASSERT_TRUE(chk::sweepRange(ip(192, 168, 1, 40), ip(255, 255, 255, 0), r));
  TEST_ASSERT_EQUAL_HEX32(ip(192, 168, 1, 1), r.first);
  TEST_ASSERT_EQUAL_HEX32(ip(192, 168, 1, 254), r.last);
  TEST_ASSERT_FALSE(r.capped);
}

void test_sweep_range_is_capped_to_a_slash24() {
  chk::SweepRange r;
  // A /16 office network: only the board's own /24 is checked.
  TEST_ASSERT_TRUE(chk::sweepRange(ip(10, 0, 7, 9), ip(255, 255, 0, 0), r));
  TEST_ASSERT_EQUAL_HEX32(ip(10, 0, 7, 1), r.first);
  TEST_ASSERT_EQUAL_HEX32(ip(10, 0, 7, 254), r.last);
  TEST_ASSERT_TRUE(r.capped);
  // A mask of all zeros (broken DHCP) is capped too, never 4 billion hosts.
  TEST_ASSERT_TRUE(chk::sweepRange(ip(10, 0, 7, 9), 0, r));
  TEST_ASSERT_EQUAL_UINT32(253, r.last - r.first);
}

void test_sweep_range_small_and_odd_masks() {
  chk::SweepRange r;
  TEST_ASSERT_TRUE(chk::sweepRange(ip(192, 168, 1, 70), ip(255, 255, 255, 192), r));  // /26
  TEST_ASSERT_EQUAL_HEX32(ip(192, 168, 1, 65), r.first);
  TEST_ASSERT_EQUAL_HEX32(ip(192, 168, 1, 126), r.last);
  TEST_ASSERT_FALSE(r.capped);
  // Not a real mask (ones after zeros): treated as a /24.
  TEST_ASSERT_TRUE(chk::sweepRange(ip(192, 168, 1, 70), ip(255, 0, 255, 0), r));
  TEST_ASSERT_EQUAL_HEX32(ip(192, 168, 1, 1), r.first);
  // Nothing to sweep.
  TEST_ASSERT_FALSE(chk::sweepRange(ip(192, 168, 1, 70), ip(255, 255, 255, 254), r));
  TEST_ASSERT_FALSE(chk::sweepRange(ip(192, 168, 1, 70), 0xFFFFFFFFu, r));
  TEST_ASSERT_FALSE(chk::sweepRange(0, ip(255, 255, 255, 0), r));
}

void test_port_list() {
  TEST_ASSERT_EQUAL_UINT(17, chk::kPortCount);
  // No duplicates, every entry named and explained.
  for (size_t i = 0; i < chk::kPortCount; ++i) {
    TEST_ASSERT_TRUE(chk::kPorts[i].port > 0);
    TEST_ASSERT_TRUE(strlen(chk::kPorts[i].service) > 0);
    TEST_ASSERT_TRUE(strncmp(chk::kPorts[i].key, "chk_svc_", 8) == 0);
    for (size_t j = i + 1; j < chk::kPortCount; ++j) TEST_ASSERT_NOT_EQUAL(chk::kPorts[i].port, chk::kPorts[j].port);
  }
  // Riskiest first.
  TEST_ASSERT_EQUAL_UINT16(23, chk::kPorts[0].port);
  TEST_ASSERT_NULL(chk::portInfo(12345));
  TEST_ASSERT_EQUAL_STRING("Telnet", chk::portInfo(23)->service);
}

void test_grade_of() {
  TEST_ASSERT_EQUAL_CHAR('A', chk::gradeOf(chk::kOk));
  TEST_ASSERT_EQUAL_CHAR('A', chk::gradeOf(chk::kInfo));
  TEST_ASSERT_EQUAL_CHAR('B', chk::gradeOf(chk::kLow));
  TEST_ASSERT_EQUAL_CHAR('C', chk::gradeOf(chk::kMedium));
  TEST_ASSERT_EQUAL_CHAR('D', chk::gradeOf(chk::kHigh));
}

void test_forward_severity() {
  TEST_ASSERT_EQUAL_UINT8(chk::kHigh, chk::forwardSev(3389, true));
  TEST_ASSERT_EQUAL_UINT8(chk::kHigh, chk::forwardSev(445, true));
  TEST_ASSERT_EQUAL_UINT8(chk::kHigh, chk::forwardSev(23, true));
  TEST_ASSERT_EQUAL_UINT8(chk::kMedium, chk::forwardSev(443, true));
  TEST_ASSERT_EQUAL_UINT8(chk::kMedium, chk::forwardSev(22, true));
  TEST_ASSERT_EQUAL_UINT8(chk::kLow, chk::forwardSev(3074, true));
  TEST_ASSERT_EQUAL_UINT8(chk::kInfo, chk::forwardSev(3389, false));
}

void test_port_severity() {
  TEST_ASSERT_EQUAL_UINT8(chk::kHigh, chk::portSev(23, false));
  TEST_ASSERT_EQUAL_UINT8(chk::kMedium, chk::portSev(3389, false));
  TEST_ASSERT_EQUAL_UINT8(chk::kLow, chk::portSev(80, true));
  TEST_ASSERT_EQUAL_UINT8(chk::kInfo, chk::portSev(22, false));
  // DNS: normal on the router, unexpected elsewhere.
  TEST_ASSERT_EQUAL_UINT8(chk::kInfo, chk::portSev(53, true));
  TEST_ASSERT_EQUAL_UINT8(chk::kLow, chk::portSev(53, false));
  TEST_ASSERT_EQUAL_UINT8(chk::kInfo, chk::portSev(12345, false));
}

int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_good_network_gets_A_with_one_row_per_check);
  RUN_TEST(test_open_and_wep_get_F);
  RUN_TEST(test_old_encryption);
  RUN_TEST(test_modern_modes_pass);
  RUN_TEST(test_wps_only_matters_with_a_password);
  RUN_TEST(test_signal_threshold);
  RUN_TEST(test_channel_crowding_and_no_scan);
  RUN_TEST(test_lookalike_is_high);
  RUN_TEST(test_small_output_buffer_is_respected);
  RUN_TEST(test_every_key_has_a_title_and_names_are_set);
  RUN_TEST(test_channel_overlap);
  RUN_TEST(test_sweep_range_home_network);
  RUN_TEST(test_sweep_range_is_capped_to_a_slash24);
  RUN_TEST(test_sweep_range_small_and_odd_masks);
  RUN_TEST(test_port_list);
  RUN_TEST(test_port_severity);
  RUN_TEST(test_grade_of);
  RUN_TEST(test_forward_severity);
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
