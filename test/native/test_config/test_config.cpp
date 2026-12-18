// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// The hotspot password (core/config.*): ships with the documented default,
// the user can save their own, a reset goes back to the default, and the
// random password older firmware saved is kept; the board is locked while
// the hotspot runs on the default.
// Host-side only:  pio test -e native
//
// Uses the real config.cpp, so it can't include fakes.cpp (which fakes
// config); it brings its own in-memory NVS store instead.

#include <unity.h>

#include "core/config.cpp"

namespace fake {
PrefStore& prefStore() {
  static PrefStore store;
  return store;
}
}  // namespace fake

namespace {

void putRaw(const char* key, const char* value) {
  Preferences p;
  p.begin("deadpixel");
  p.putString(key, value);
}

bool hasRaw(const char* key) {
  Preferences p;
  p.begin("deadpixel");
  return p.isKey(key);
}

}  // namespace

void setUp() {
  fake::clearPrefs();
  config::begin();
}
void tearDown() {}

void test_new_board_uses_the_default() {
  TEST_ASSERT_EQUAL_STRING("deadpixel", config::apPassword().c_str());
  TEST_ASSERT_EQUAL_STRING(config::kDefaultApPassword, config::apPassword().c_str());
  TEST_ASSERT_TRUE(config::apPasswordIsDefault());
  // WPA2 needs 8 characters or more, so the default itself must qualify.
  TEST_ASSERT_GREATER_OR_EQUAL(8, strlen(config::kDefaultApPassword));
}

void test_own_password_is_saved_and_used() {
  TEST_ASSERT_NULL(config::setApPassword("correct horse 42"));
  TEST_ASSERT_EQUAL_STRING("correct horse 42", config::apPassword().c_str());
  TEST_ASSERT_FALSE(config::apPasswordIsDefault());
  // Still there after a "reboot".
  config::begin();
  TEST_ASSERT_EQUAL_STRING("correct horse 42", config::apPassword().c_str());
}

void test_reset_goes_back_to_the_default() {
  TEST_ASSERT_NULL(config::setApPassword("my-own-pass"));
  config::resetApPassword();
  TEST_ASSERT_EQUAL_STRING("deadpixel", config::apPassword().c_str());
  TEST_ASSERT_TRUE(config::apPasswordIsDefault());
}

void test_bad_passwords_are_refused_and_change_nothing() {
  TEST_ASSERT_NULL(config::setApPassword("keep-this-one"));
  TEST_ASSERT_NOT_NULL(config::setApPassword(nullptr));
  TEST_ASSERT_NOT_NULL(config::setApPassword(""));
  TEST_ASSERT_NOT_NULL(config::setApPassword("short77"));           // 7
  TEST_ASSERT_NOT_NULL(config::setApPassword("deadpixel"));         // the default
  TEST_ASSERT_NOT_NULL(config::setApPassword("tab\there-pass"));    // control char
  TEST_ASSERT_NOT_NULL(config::setApPassword("caf\xc3\xa9-p\xc3\xa4ss"));  // UTF-8
  std::string tooLong(64, 'a');
  TEST_ASSERT_NOT_NULL(config::setApPassword(tooLong.c_str()));
  TEST_ASSERT_EQUAL_STRING("keep-this-one", config::apPassword().c_str());
}

void test_length_edges() {
  TEST_ASSERT_NULL(config::checkApPassword("12345678"));           // 8: smallest
  std::string longest(63, 'z');
  TEST_ASSERT_NULL(config::checkApPassword(longest.c_str()));     // 63: largest
  TEST_ASSERT_NULL(config::checkApPassword("a b ~!@#$%^&*()"));   // spaces + symbols
}

void test_old_random_password_is_kept() {
  // Older firmware saved a random per-board password under "ap_pass". An
  // update must keep it (and so stay unlocked), not fall back to the default.
  putRaw("ap_pass", "abcd2345efgh");
  config::begin();
  TEST_ASSERT_FALSE(hasRaw("ap_pass"));
  TEST_ASSERT_EQUAL_STRING("abcd2345efgh", config::apPassword().c_str());
  TEST_ASSERT_FALSE(config::apPasswordIsDefault());
  TEST_ASSERT_FALSE(config::hotspotLocked());
}

void test_old_password_never_replaces_the_users_own() {
  TEST_ASSERT_NULL(config::setApPassword("my own one 7"));
  putRaw("ap_pass", "abcd2345efgh");
  config::begin();
  TEST_ASSERT_FALSE(hasRaw("ap_pass"));
  TEST_ASSERT_EQUAL_STRING("my own one 7", config::apPassword().c_str());
}

void test_unusable_old_password_is_dropped() {
  putRaw("ap_pass", "short");
  config::begin();
  TEST_ASSERT_FALSE(hasRaw("ap_pass"));
  TEST_ASSERT_TRUE(config::apPasswordIsDefault());
  TEST_ASSERT_TRUE(config::hotspotLocked());
}

void test_lock_follows_the_running_password() {
  // New board: locked.
  TEST_ASSERT_TRUE(config::hotspotLocked());
  // Saved, but the hotspot still runs on the default until the restart.
  TEST_ASSERT_NULL(config::setApPassword("correct horse 42"));
  TEST_ASSERT_TRUE(config::hotspotLocked());
  config::begin();  // the restart
  TEST_ASSERT_FALSE(config::hotspotLocked());
  // BOOT 5 s / "Back to default": locked again after the restart.
  config::resetApPassword();
  config::begin();
  TEST_ASSERT_TRUE(config::hotspotLocked());
}

void test_damaged_entry_falls_back_to_the_default() {
  putRaw("ap_pw", "short");
  TEST_ASSERT_EQUAL_STRING("deadpixel", config::apPassword().c_str());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_new_board_uses_the_default);
  RUN_TEST(test_own_password_is_saved_and_used);
  RUN_TEST(test_reset_goes_back_to_the_default);
  RUN_TEST(test_bad_passwords_are_refused_and_change_nothing);
  RUN_TEST(test_length_edges);
  RUN_TEST(test_old_random_password_is_kept);
  RUN_TEST(test_old_password_never_replaces_the_users_own);
  RUN_TEST(test_unusable_old_password_is_dropped);
  RUN_TEST(test_lock_follows_the_running_password);
  RUN_TEST(test_damaged_entry_falls_back_to_the_default);
  return UNITY_END();
}
