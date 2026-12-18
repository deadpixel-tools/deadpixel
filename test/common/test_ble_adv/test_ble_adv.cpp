// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// Stage 6: the Bluetooth advertisement parser and classifier (ble_adv.*).
//
// Runs in BOTH places:
//   pio test -e native      on the PC / in CI
//   pio test -e devicetest  on the DevKit (same code on the real chip)
//
// Each test builds an advertisement byte by byte (the way a real device
// sends it) and checks what DeadPixel makes of it.

#include <unity.h>

#include <string.h>

#include "core/recon/ble_adv.cpp"  // the code under test (pure, no radio)

using namespace ble_adv;

namespace {

Info parseBytes(const uint8_t* d, size_t n) {
  Info i;
  parse(d, n, i);
  return i;
}
#define PARSE(...)                                     \
  ([] {                                                \
    static const uint8_t b[] = {__VA_ARGS__};          \
    return parseBytes(b, sizeof(b));                   \
  }())

}  // namespace

void setUp() {}
void tearDown() {}

// --- AD structure basics ----------------------------------------------------

void test_empty_advert_is_unknown() {
  Info i = parseBytes(nullptr, 0);
  TEST_ASSERT_EQUAL(Kind::Unknown, i.kind);
  TEST_ASSERT_EQUAL(TrackerState::NotTracker, i.tracker);
  TEST_ASSERT_EQUAL_STRING("", i.name);
  TEST_ASSERT_EQUAL_INT8(kNoTxPower, i.txPower);
}

void test_flags_name_txpower_appearance() {
  Info i = PARSE(0x02, 0x01, 0x06,                    // flags = 0x06
                 0x05, 0x09, 'P', 'i', 'x', 'l',      // complete name
                 0x02, 0x0A, 0xF4,                    // TX power -12 dBm
                 0x03, 0x19, 0xC1, 0x03);             // appearance 0x03C1
  TEST_ASSERT_TRUE(i.hasFlags);
  TEST_ASSERT_EQUAL_HEX8(0x06, i.flags);
  TEST_ASSERT_EQUAL_STRING("Pixl", i.name);
  TEST_ASSERT_TRUE(i.nameComplete);
  TEST_ASSERT_EQUAL_INT8(-12, i.txPower);
  TEST_ASSERT_EQUAL_HEX16(0x03C1, i.appearance);
  TEST_ASSERT_EQUAL(Kind::Named, i.kind);
}

void test_complete_name_beats_short_name_either_order() {
  Info a = PARSE(0x04, 0x08, 'S', 'h', 'o', 0x05, 0x09, 'F', 'u', 'l', 'l');
  TEST_ASSERT_EQUAL_STRING("Full", a.name);
  Info b = PARSE(0x05, 0x09, 'F', 'u', 'l', 'l', 0x04, 0x08, 'S', 'h', 'o');
  TEST_ASSERT_EQUAL_STRING("Full", b.name);
  Info c = PARSE(0x04, 0x08, 'S', 'h', 'o');
  TEST_ASSERT_EQUAL_STRING("Sho", c.name);
  TEST_ASSERT_FALSE(c.nameComplete);
}

void test_long_name_cut_without_splitting_utf8() {
  // 23 ASCII bytes then "é" (2 bytes) crosses the 24-byte limit: the whole
  // character must go, never half of it.
  uint8_t b[2 + 25];
  b[0] = 26;
  b[1] = 0x09;
  memset(b + 2, 'a', 23);
  b[25] = 0xC3;
  b[26] = 0xA9;
  Info i = parseBytes(b, sizeof(b));
  TEST_ASSERT_EQUAL_size_t(23, strlen(i.name));
}

void test_control_characters_in_name_are_replaced() {
  Info i = PARSE(0x04, 0x09, 'a', 0x07, 'b');
  TEST_ASSERT_EQUAL_STRING("a?b", i.name);
}

void test_non_utf8_bytes_in_name_are_replaced() {
  // 0xFF and a lone 0xC3 aren't UTF-8; the phone's link would drop on them.
  Info i = PARSE(0x05, 0x09, 'a', 0xFF, 'b', 0xC3);
  TEST_ASSERT_EQUAL_STRING("a?b?", i.name);
}

void test_uuid_list_dedups_and_caps_at_four() {
  Info i = PARSE(0x0D, 0x03, 0x0D, 0x18, 0x0F, 0x18, 0x0D, 0x18, 0x0A, 0x18, 0x00, 0x18, 0x01, 0x18);
  TEST_ASSERT_EQUAL_UINT8(kUuidMax, i.uuidCount);
  TEST_ASSERT_EQUAL_HEX16(0x180D, i.uuids[0]);
  TEST_ASSERT_EQUAL_HEX16(0x180F, i.uuids[1]);
  TEST_ASSERT_EQUAL_HEX16(0x180A, i.uuids[2]);
  TEST_ASSERT_EQUAL_HEX16(0x1800, i.uuids[3]);
}

void test_manufacturer_data_kept_and_truncated() {
  // Company 0x0059 (Nordic) + 14 bytes: 12 kept, total remembered.
  Info i = PARSE(0x11, 0xFF, 0x59, 0x00, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14);
  TEST_ASSERT_TRUE(i.hasMfr);
  TEST_ASSERT_EQUAL_HEX16(0x0059, i.company);
  TEST_ASSERT_EQUAL_UINT8(kMfrMax, i.mfrLen);
  TEST_ASSERT_EQUAL_UINT8(14, i.mfrTotal);
  TEST_ASSERT_EQUAL_UINT8(12, i.mfr[11]);
  TEST_ASSERT_EQUAL_STRING("Nordic Semiconductor", companyName(i.company));
  TEST_ASSERT_NULL(companyName(0x7777));
}

void test_malformed_length_stops_cleanly() {
  // Second structure claims 9 bytes but only 2 follow: keep the first, stop.
  Info i = PARSE(0x02, 0x01, 0x1A, 0x09, 0x09, 'X', 'Y');
  TEST_ASSERT_TRUE(i.hasFlags);
  TEST_ASSERT_EQUAL_STRING("", i.name);
  // Zero length = padding: the rest is ignored.
  Info j = PARSE(0x00, 0x05, 0x09, 'N', 'o', 'p', 'e');
  TEST_ASSERT_EQUAL_STRING("", j.name);
}

void test_every_truncation_of_a_rich_advert_is_safe() {
  // Chop a realistic advert at every length: the parser must never read past
  // the end (the sanitizer build in CI turns any overread into a failure).
  static const uint8_t full[] = {0x02, 0x01, 0x06, 0x03, 0x03, 0xAA, 0xFE, 0x07, 0x16, 0xAA, 0xFE,
                                 0x00, 0xEB, 0x01, 0x02, 0x09, 0xFF, 0x4C, 0x00, 0x12, 0x19, 0x10,
                                 0x01, 0x02, 0x03, 0x04, 0x09, 'D', 'P'};
  for (size_t n = 0; n <= sizeof(full); ++n) {
    uint8_t* copy = new uint8_t[n ? n : 1];
    memcpy(copy, full, n);
    Info i;
    parse(copy, n, i);
    delete[] copy;
  }
  TEST_PASS();
}

// --- Trackers -----------------------------------------------------------------

void test_findmy_separated_near_and_unknown() {
  // Apple 0x004C, type 0x12 length 0x19 = away from owner.
  Info sep = PARSE(0x1E, 0xFF, 0x4C, 0x00, 0x12, 0x19, 0x10, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
                   15, 16, 17, 18, 19, 20, 21, 22, 23, 24);
  TEST_ASSERT_EQUAL(Kind::FindMy, sep.kind);
  TEST_ASSERT_EQUAL(TrackerState::Separated, sep.tracker);
  TEST_ASSERT_TRUE(isTracker(sep.kind));
  Info near = PARSE(0x07, 0xFF, 0x4C, 0x00, 0x12, 0x02, 0x00, 0x00);
  TEST_ASSERT_EQUAL(Kind::FindMy, near.kind);
  TEST_ASSERT_EQUAL(TrackerState::NearOwner, near.tracker);
  Info odd = PARSE(0x07, 0xFF, 0x4C, 0x00, 0x12, 0x05, 0x00, 0x00);
  TEST_ASSERT_EQUAL(TrackerState::Unknown, odd.tracker);
}

void test_dult_near_owner_bit_and_network() {
  Info near = PARSE(0x05, 0x16, 0xB2, 0xFC, 0x02, 0x01);
  TEST_ASSERT_EQUAL(Kind::DultTracker, near.kind);
  TEST_ASSERT_EQUAL(TrackerState::NearOwner, near.tracker);
  TEST_ASSERT_EQUAL_UINT8(2, near.dultNetwork);
  Info sep = PARSE(0x05, 0x16, 0xB2, 0xFC, 0x01, 0x00);
  TEST_ASSERT_EQUAL(TrackerState::Separated, sep.tracker);
  TEST_ASSERT_EQUAL_UINT8(1, sep.dultNetwork);
}

void test_findhub_frames_and_eddystone_beacon() {
  Info hub = PARSE(0x04, 0x16, 0xAA, 0xFE, 0x41);
  TEST_ASSERT_EQUAL(Kind::FindHub, hub.kind);
  TEST_ASSERT_EQUAL(TrackerState::Separated, hub.tracker);
  Info hub40 = PARSE(0x04, 0x16, 0xAA, 0xFE, 0x40);
  TEST_ASSERT_EQUAL(Kind::FindHub, hub40.kind);
  TEST_ASSERT_EQUAL(TrackerState::Unknown, hub40.tracker);
  Info uid = PARSE(0x03, 0x03, 0xAA, 0xFE, 0x05, 0x16, 0xAA, 0xFE, 0x00, 0xEB);
  TEST_ASSERT_EQUAL(Kind::Eddystone, uid.kind);
  TEST_ASSERT_FALSE(isTracker(uid.kind));
}

void test_smarttag_and_tile() {
  Info tag = PARSE(0x05, 0x16, 0x5A, 0xFD, 0x10, 0x00);
  TEST_ASSERT_EQUAL(Kind::SmartTag, tag.kind);
  TEST_ASSERT_EQUAL(TrackerState::Unknown, tag.tracker);
  Info tileA = PARSE(0x03, 0x03, 0xEC, 0xFE);
  TEST_ASSERT_EQUAL(Kind::Tile, tileA.kind);
  Info tileB = PARSE(0x03, 0x03, 0xED, 0xFE);
  TEST_ASSERT_EQUAL(Kind::Tile, tileB.kind);
}

// --- Other device families ----------------------------------------------------

void test_ibeacon_and_other_apple() {
  uint8_t b[27] = {0x1A, 0xFF, 0x4C, 0x00, 0x02, 0x15};
  Info ib = parseBytes(b, sizeof(b));
  TEST_ASSERT_EQUAL(Kind::IBeacon, ib.kind);
  Info phone = PARSE(0x07, 0xFF, 0x4C, 0x00, 0x10, 0x05, 0x01, 0x18);
  TEST_ASSERT_EQUAL(Kind::AppleDevice, phone.kind);
  TEST_ASSERT_EQUAL(TrackerState::NotTracker, phone.tracker);
}

void test_fastpair_microsoft_named_unknown() {
  Info fp = PARSE(0x06, 0x16, 0x2C, 0xFE, 0x5A, 0x1D, 0x07);
  TEST_ASSERT_EQUAL(Kind::FastPair, fp.kind);
  Info ms = PARSE(0x06, 0xFF, 0x06, 0x00, 0x03, 0x00, 0x80);
  TEST_ASSERT_EQUAL(Kind::MicrosoftDevice, ms.kind);
  Info named = PARSE(0x03, 0x09, 'H', 'i');
  TEST_ASSERT_EQUAL(Kind::Named, named.kind);
  Info unk = PARSE(0x03, 0xFF, 0x34, 0x12);
  TEST_ASSERT_EQUAL(Kind::Unknown, unk.kind);
}

void test_every_kind_has_names_for_the_ui() {
  for (uint8_t k = 0; k <= static_cast<uint8_t>(Kind::Named); ++k) {
    const Kind kind = static_cast<Kind>(k);
    TEST_ASSERT_NOT_NULL(kindName(kind));
    TEST_ASSERT_NOT_NULL(kindLabel(kind));
    if (kind != Kind::Unknown) TEST_ASSERT_NOT_EQUAL(0, strcmp(kindName(kind), "unknown"));
  }
  TEST_ASSERT_EQUAL_STRING("separated", trackerName(TrackerState::Separated));
  TEST_ASSERT_EQUAL_STRING("near_owner", trackerName(TrackerState::NearOwner));
}

// --- Address types -------------------------------------------------------------

void test_address_types_from_top_bits() {
  const uint8_t stat[6] = {0xC1, 0, 0, 0, 0, 0}, rpa[6] = {0x41, 0, 0, 0, 0, 0},
                nrpa[6] = {0x01, 0, 0, 0, 0, 0}, res[6] = {0x81, 0, 0, 0, 0, 0};
  TEST_ASSERT_EQUAL(AddrType::Public, addrType(stat, false));
  TEST_ASSERT_EQUAL(AddrType::RandomStatic, addrType(stat, true));
  TEST_ASSERT_EQUAL(AddrType::Resolvable, addrType(rpa, true));
  TEST_ASSERT_EQUAL(AddrType::NonResolvable, addrType(nrpa, true));
  TEST_ASSERT_EQUAL(AddrType::RandomOther, addrType(res, true));
  TEST_ASSERT_EQUAL_STRING("resolvable", addrTypeName(AddrType::Resolvable));
}

int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_empty_advert_is_unknown);
  RUN_TEST(test_flags_name_txpower_appearance);
  RUN_TEST(test_complete_name_beats_short_name_either_order);
  RUN_TEST(test_long_name_cut_without_splitting_utf8);
  RUN_TEST(test_control_characters_in_name_are_replaced);
  RUN_TEST(test_non_utf8_bytes_in_name_are_replaced);
  RUN_TEST(test_uuid_list_dedups_and_caps_at_four);
  RUN_TEST(test_manufacturer_data_kept_and_truncated);
  RUN_TEST(test_malformed_length_stops_cleanly);
  RUN_TEST(test_every_truncation_of_a_rich_advert_is_safe);
  RUN_TEST(test_findmy_separated_near_and_unknown);
  RUN_TEST(test_dult_near_owner_bit_and_network);
  RUN_TEST(test_findhub_frames_and_eddystone_beacon);
  RUN_TEST(test_smarttag_and_tile);
  RUN_TEST(test_ibeacon_and_other_apple);
  RUN_TEST(test_fastpair_microsoft_named_unknown);
  RUN_TEST(test_every_kind_has_names_for_the_ui);
  RUN_TEST(test_address_types_from_top_bits);
  return UNITY_END();
}

#ifdef ARDUINO
#include <Arduino.h>
void setup() {
  delay(2000);  // let the serial monitor attach
  runAll();
}
void loop() {}
#else
int main() { return runAll(); }
#endif
