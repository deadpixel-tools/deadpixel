// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// core/history/hist_format: export text (JSON, Wigle CSV) and filters.
// Runs on the PC (pio test -e native) and on the board (pio test -e devicetest).

#include <string.h>
#include <unity.h>

#include "core/history/hist_format.cpp"

namespace {
const int64_t kBoot = 1797177600000LL;  // 2026-12-13 16:00:00 UTC at power-up

hist::Rec ap() {
  hist::Rec r;
  memset(&r, 0, sizeof(r));
  r.kind = hist::kAp;
  const uint8_t m[6] = {0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03};
  memcpy(r.mac, m, 6);
  r.first = 60000;    // 16:01:00
  r.last = 600000;    // 16:10:00
  r.rssi = -48;
  r.channel = 6;
  r.sec = 4;          // WPA2
  r.flags = hist::kFlagWps;
  hist::setName(r, "Cafe, \"Pixel\"");
  return r;
}

const char* alertName(uint8_t k) { return k == 1 ? "evil_twin" : ""; }
}  // namespace

void setUp() {}
void tearDown() {}

void test_parse_kinds() {
  TEST_ASSERT_EQUAL_UINT8(hist::kWantAll, hist::parseKinds(""));
  TEST_ASSERT_EQUAL_UINT8(hist::kWantAll, hist::parseKinds(nullptr));
  TEST_ASSERT_EQUAL_UINT8(hist::kWantAlert, hist::parseKinds("alert"));
  TEST_ASSERT_EQUAL_UINT8(hist::kWantAp | hist::kWantBle, hist::parseKinds("ap,ble"));
  TEST_ASSERT_EQUAL_UINT8(hist::kWantAll, hist::parseKinds("nonsense"));
}

void test_utc_text() {
  char t[20];
  hist::utcText(0, t);
  TEST_ASSERT_EQUAL_STRING("1970-01-01 00:00:00", t);
  hist::utcText(1797177600UL + 61, t);
  TEST_ASSERT_EQUAL_STRING("2026-12-13 16:01:01", t);
  hist::utcText(1709164800UL, t);  // leap day
  TEST_ASSERT_EQUAL_STRING("2024-02-29 00:00:00", t);
}

void test_filters() {
  const hist::Rec r = ap();
  hist::Filter f;
  TEST_ASSERT_TRUE(hist::passes(r, kBoot, f));
  TEST_ASSERT_TRUE(hist::passes(r, 0, f));             // no time filter: no clock needed
  f.kinds = hist::kWantAlert;
  TEST_ASSERT_FALSE(hist::passes(r, kBoot, f));
  f = hist::Filter();
  f.lastAfter = 1797177600UL + 600;                     // last seen exactly then
  TEST_ASSERT_TRUE(hist::passes(r, kBoot, f));
  f.lastAfter += 1;
  TEST_ASSERT_FALSE(hist::passes(r, kBoot, f));
  f = hist::Filter();
  f.firstAfter = 1797177600UL + 120;                    // first seen before this: not new
  TEST_ASSERT_FALSE(hist::passes(r, kBoot, f));
  f.firstAfter = 1797177600UL + 30;
  TEST_ASSERT_TRUE(hist::passes(r, kBoot, f));
  TEST_ASSERT_FALSE(hist::passes(r, 0, f));            // time filter, no clock: left out
}

void test_csv_and_json_escaping() {
  char out[64];
  hist::csvField("plain", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("plain", out);
  hist::csvField("a,\"b\"\nc", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("\"a,\"\"b\"\"c\"", out);
  // Formula trick: spreadsheets must see these as text.
  hist::csvField("=HYPERLINK(\"x\")", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("\"'=HYPERLINK(\"\"x\"\")\"", out);
  hist::csvField("+1", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("'+1", out);
  hist::csvField("-2", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("'-2", out);
  hist::csvField("@SUM(A1)", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("'@SUM(A1)", out);
  hist::csvField("\tcmd", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("'\tcmd", out);
  hist::csvField("\r\n=1+1", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("\"'=1+1\"", out);
  hist::csvField("Cafe-WiFi = ok", out, sizeof(out));  // only the first character counts
  TEST_ASSERT_EQUAL_STRING("Cafe-WiFi = ok", out);
  hist::csvField("", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("", out);
  hist::jsonString("say \"hi\"\\\x01", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("\"say \\\"hi\\\"\\\\\\u0001\"", out);
  TEST_ASSERT_EQUAL_size_t(0, hist::jsonString("too long for this", out, 5));
}

void test_wigle_auth() {
  char a[64];
  hist::wigleAuth(0, a, sizeof(a));
  TEST_ASSERT_EQUAL_STRING("[ESS]", a);
  hist::wigleAuth(4 | 8, a, sizeof(a));
  TEST_ASSERT_EQUAL_STRING("[WPA2-PSK-CCMP][WPA3-SAE-CCMP][ESS]", a);
  hist::wigleAuth(4 | 16, a, sizeof(a));
  TEST_ASSERT_EQUAL_STRING("[WPA2-EAP-CCMP][ESS]", a);
}

void test_wigle_rows() {
  char out[256];
  TEST_ASSERT_TRUE(hist::wigleHeader("1.0", out, sizeof(out)) > 0);
  TEST_ASSERT_NOT_NULL(strstr(out, "WigleWifi-1.4"));
  const hist::Rec r = ap();
  TEST_ASSERT_TRUE(hist::recordWigle(r, kBoot, out, sizeof(out)) > 0);
  TEST_ASSERT_EQUAL_STRING(
      "AA:BB:CC:01:02:03,\"Cafe, \"\"Pixel\"\"\",[WPA2-PSK-CCMP][ESS],2026-12-13 16:01:00,6,-48,,,,,WIFI\r\n", out);
  hist::Rec c = r;
  c.kind = hist::kClient;
  TEST_ASSERT_EQUAL_size_t(0, hist::recordWigle(c, kBoot, out, sizeof(out)));
}

void test_json_records() {
  char out[640];
  const hist::Rec r = ap();
  TEST_ASSERT_TRUE(hist::recordJson(r, kBoot, 7, alertName, out, sizeof(out)) > 0);
  TEST_ASSERT_NOT_NULL(strstr(out, "\"kind\":\"ap\""));
  TEST_ASSERT_NOT_NULL(strstr(out, "\"session\":7"));
  TEST_ASSERT_NOT_NULL(strstr(out, "\"first\":1797177660"));
  TEST_ASSERT_NOT_NULL(strstr(out, "\"ssid\":\"Cafe, \\\"Pixel\\\"\""));
  TEST_ASSERT_NOT_NULL(strstr(out, "\"wps\":true"));
  // No clock: no epoch times, only ms since power-up.
  TEST_ASSERT_TRUE(hist::recordJson(r, 0, 7, alertName, out, sizeof(out)) > 0);
  TEST_ASSERT_NULL(strstr(out, "\"first\":"));
  TEST_ASSERT_NOT_NULL(strstr(out, "\"first_ms\":60000"));
  hist::Rec a = r;
  a.kind = hist::kAlert;
  a.extra = 1;
  a.sec = 3;
  TEST_ASSERT_TRUE(hist::recordJson(a, kBoot, 7, alertName, out, sizeof(out)) > 0);
  TEST_ASSERT_NOT_NULL(strstr(out, "\"alert\":\"evil_twin\""));
  TEST_ASSERT_EQUAL_size_t(0, hist::recordJson(r, kBoot, 7, alertName, out, 40));  // doesn't fit
  TEST_ASSERT_EQUAL_STRING("", out);
}

int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_parse_kinds);
  RUN_TEST(test_utc_text);
  RUN_TEST(test_filters);
  RUN_TEST(test_csv_and_json_escaping);
  RUN_TEST(test_wigle_auth);
  RUN_TEST(test_wigle_rows);
  RUN_TEST(test_json_records);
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
