// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// core/lockout.h: while the hotspot runs on the shipped password, phones may
// only set their own; wired clients (serial, CYD screen) stay trusted.
// Runs on the PC (pio test -e native) and on the board (pio test -e devicetest).

#include <unity.h>

#include "core/lockout.h"

namespace {
constexpr uint32_t kPhone = 1;  // WebSocket clients count up from 1
}

void setUp() {}
void tearDown() {}

void test_unlocked_allows_everything() {
  TEST_ASSERT_NULL(lockout::refusal(kPhone, "net.join", false));
  TEST_ASSERT_NULL(lockout::refusal(kPhone, "hist.clear", false));
  TEST_ASSERT_NULL(lockout::refusal(kPhone, "sys.restart", false));
}

void test_locked_phone_may_only_set_a_password() {
  TEST_ASSERT_NULL(lockout::refusal(kPhone, "hello", true));
  TEST_ASSERT_NULL(lockout::refusal(kPhone, "ping", true));
  TEST_ASSERT_NULL(lockout::refusal(kPhone, "hotspot.status", true));
  TEST_ASSERT_NULL(lockout::refusal(kPhone, "hotspot.setpass", true));
  const char* refused[] = {"net.join", "net.status", "wifi.scan", "sniff.start", "monitor.start", "ble.start",
                           "checkup.start", "checkup.consent", "hist.clear", "hist.peek", "hist.save",
                           "sys.restart", "sys.info", "demo.set", "hotspot.resetpass", "names.set",
                           "time.set", "unknown.thing", ""};
  for (const char* c : refused) {
    const char* why = lockout::refusal(kPhone, c, true);
    TEST_ASSERT_NOT_NULL_MESSAGE(why, c);
    TEST_ASSERT_EQUAL_INT(0, strncmp(why, "locked", 6));
  }
  TEST_ASSERT_NOT_NULL(lockout::refusal(kPhone, nullptr, true));
  // Names that merely start like an allowed one don't count.
  TEST_ASSERT_NOT_NULL(lockout::refusal(kPhone, "hello2", true));
  TEST_ASSERT_NOT_NULL(lockout::refusal(kPhone, "hotspot.setpas", true));
}

void test_reset_is_wired_only() {
  const char* why = lockout::refusal(kPhone, "hotspot.resetpass", false);
  TEST_ASSERT_NOT_NULL(why);
  TEST_ASSERT_EQUAL_INT(0, strncmp(why, "wired", 5));
  TEST_ASSERT_NULL(lockout::refusal(lockout::kSerialClientId, "hotspot.resetpass", false));
  TEST_ASSERT_NULL(lockout::refusal(lockout::kScreenClientId, "hotspot.resetpass", true));
  TEST_ASSERT_NULL(lockout::refusal(kPhone, "hotspot.setpass", false));
  TEST_ASSERT_NULL(lockout::refusal(kPhone, "hotspot.resetpas", false));
}

void test_wired_clients_stay_trusted() {
  TEST_ASSERT_NULL(lockout::refusal(lockout::kSerialClientId, "net.join", true));
  TEST_ASSERT_NULL(lockout::refusal(lockout::kScreenClientId, "monitor.start", true));
}

void test_locked_paths() {
  TEST_ASSERT_FALSE(lockout::pathRefused("/", true));
  TEST_ASSERT_FALSE(lockout::pathRefused("/index.html", true));
  TEST_ASSERT_FALSE(lockout::pathRefused("/learn.json", true));
  TEST_ASSERT_FALSE(lockout::pathRefused("/data.json", true));  // "d" only as a whole folder name
  TEST_ASSERT_TRUE(lockout::pathRefused("/x/history.json", true));
  TEST_ASSERT_TRUE(lockout::pathRefused("/x/wigle.csv", true));
  TEST_ASSERT_TRUE(lockout::pathRefused("/d/h/00001.dph", true));
  TEST_ASSERT_TRUE(lockout::pathRefused("/d", true));
  TEST_ASSERT_TRUE(lockout::pathRefused("//d/h/00001.dph", true));
  TEST_ASSERT_TRUE(lockout::pathRefused("/./d/h/00001.dph", true));
  TEST_ASSERT_TRUE(lockout::pathRefused("/fonts/../d/h/00001.dph", true));
  TEST_ASSERT_TRUE(lockout::pathRefused(nullptr, true));
  TEST_ASSERT_FALSE(lockout::pathRefused("/x/history.json", false));
}

void test_locked_events() {
  TEST_ASSERT_TRUE(lockout::eventAllowedWhileLocked(R"({"type":"evt","event":"telemetry","data":{}})"));
  TEST_ASSERT_FALSE(lockout::eventAllowedWhileLocked(R"({"type":"evt","event":"log","data":{}})"));
  TEST_ASSERT_FALSE(lockout::eventAllowedWhileLocked(R"({"type":"evt","event":"monitor.alert","data":{}})"));
  TEST_ASSERT_FALSE(lockout::eventAllowedWhileLocked(R"({"type":"evt","event":"log","data":{"msg":"\"event\":\"telemetry\","}})"));
  TEST_ASSERT_FALSE(lockout::eventAllowedWhileLocked(nullptr));
}

int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_unlocked_allows_everything);
  RUN_TEST(test_locked_phone_may_only_set_a_password);
  RUN_TEST(test_reset_is_wired_only);
  RUN_TEST(test_wired_clients_stay_trusted);
  RUN_TEST(test_locked_paths);
  RUN_TEST(test_locked_events);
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
