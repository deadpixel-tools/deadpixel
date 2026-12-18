// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// core/web_guard.h: only DeadPixel's own page may use the board (Host and
// Origin checks, page token). Runs on the PC (pio test -e native) and on the
// board (pio test -e devicetest).

#include <unity.h>

#include "core/web_guard.h"

namespace {
constexpr const char* kAp = "192.168.4.1";
}

void setUp() {}
void tearDown() {}

void test_host() {
  TEST_ASSERT_TRUE(web_guard::hostAllowed("192.168.4.1", kAp));
  TEST_ASSERT_TRUE(web_guard::hostAllowed("192.168.4.1:80", kAp));
  TEST_ASSERT_TRUE(web_guard::hostAllowed("deadpixel.local", kAp));
  TEST_ASSERT_TRUE(web_guard::hostAllowed("DeadPixel.Local", kAp));
  TEST_ASSERT_TRUE(web_guard::hostAllowed("deadpixel.local.", kAp));
  TEST_ASSERT_TRUE(web_guard::hostAllowed("deadpixel.local:80", kAp));
  TEST_ASSERT_TRUE(web_guard::hostAllowed(nullptr, kAp));
  TEST_ASSERT_TRUE(web_guard::hostAllowed("", kAp));
  TEST_ASSERT_FALSE(web_guard::hostAllowed("evil.example", kAp));
  TEST_ASSERT_FALSE(web_guard::hostAllowed("192.168.4.1.evil.example", kAp));
  TEST_ASSERT_FALSE(web_guard::hostAllowed("deadpixel.local.evil.example", kAp));
  TEST_ASSERT_FALSE(web_guard::hostAllowed("192.168.4.10", kAp));
  TEST_ASSERT_FALSE(web_guard::hostAllowed("192.168.4.1:8080", kAp));
  TEST_ASSERT_FALSE(web_guard::hostAllowed("x192.168.4.1", kAp));
}

void test_origin() {
  TEST_ASSERT_TRUE(web_guard::originAllowed("http://192.168.4.1", kAp));
  TEST_ASSERT_TRUE(web_guard::originAllowed("http://deadpixel.local", kAp));
  TEST_ASSERT_TRUE(web_guard::originAllowed("http://192.168.4.1:80", kAp));
  TEST_ASSERT_TRUE(web_guard::originAllowed(nullptr, kAp));  // non-browser tool
  TEST_ASSERT_FALSE(web_guard::originAllowed("http://evil.example", kAp));
  TEST_ASSERT_FALSE(web_guard::originAllowed("https://192.168.4.1", kAp));
  TEST_ASSERT_FALSE(web_guard::originAllowed("null", kAp));  // sandboxed frames, file://
  TEST_ASSERT_FALSE(web_guard::originAllowed("http://192.168.4.1.evil.example", kAp));
  TEST_ASSERT_FALSE(web_guard::originAllowed("http://192.168.4.1/", kAp));
  TEST_ASSERT_FALSE(web_guard::originAllowed("http://", kAp));
}

void test_token() {
  const char* t = "0123456789abcdef0123456789abcdef";
  TEST_ASSERT_TRUE(web_guard::tokenMatches("0123456789abcdef0123456789abcdef", t));
  TEST_ASSERT_FALSE(web_guard::tokenMatches("0123456789abcdef0123456789abcdee", t));
  TEST_ASSERT_FALSE(web_guard::tokenMatches("0123456789abcdef", t));
  TEST_ASSERT_FALSE(web_guard::tokenMatches("", t));
  TEST_ASSERT_FALSE(web_guard::tokenMatches(nullptr, t));
  TEST_ASSERT_FALSE(web_guard::tokenMatches("", ""));  // no token made yet: nothing passes
}

void test_raw_data() {
  TEST_ASSERT_TRUE(web_guard::rawDataRefused("/d/h/00001.dph"));
  TEST_ASSERT_TRUE(web_guard::rawDataRefused("/d"));
  TEST_ASSERT_TRUE(web_guard::rawDataRefused("/d/"));
  TEST_ASSERT_TRUE(web_guard::rawDataRefused("//d/h/00001.dph"));
  TEST_ASSERT_TRUE(web_guard::rawDataRefused("/./d/h/00001.dph"));
  TEST_ASSERT_TRUE(web_guard::rawDataRefused("/img/../d/h/00001.dph"));
  TEST_ASSERT_TRUE(web_guard::rawDataRefused(nullptr));
  TEST_ASSERT_FALSE(web_guard::rawDataRefused("/"));
  TEST_ASSERT_FALSE(web_guard::rawDataRefused("/index.html"));
  TEST_ASSERT_FALSE(web_guard::rawDataRefused("/learn.json"));
  TEST_ASSERT_FALSE(web_guard::rawDataRefused("/data.json"));  // "d" only as a whole folder
  TEST_ASSERT_FALSE(web_guard::rawDataRefused("/img/d/x.svg"));  // only the first folder
  TEST_ASSERT_FALSE(web_guard::rawDataRefused("/x/history.json"));
}

int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_host);
  RUN_TEST(test_raw_data);
  RUN_TEST(test_origin);
  RUN_TEST(test_token);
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
