// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// core/safe_text.h: names heard over the air become text the phone's
// WebSocket accepts (valid UTF-8, no control characters), whatever bytes
// arrive. Runs on the PC (pio test -e native) and on the board
// (pio test -e devicetest).

#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "core/safe_text.h"

namespace {

// Same rules as a browser: is this whole string valid UTF-8?
bool validUtf8(const char* s) {
  const uint8_t* p = reinterpret_cast<const uint8_t*>(s);
  size_t n = strlen(s);
  for (size_t i = 0; i < n;) {
    const size_t len = safe_text::utf8Len(p + i, n - i);
    if (!len) return false;
    i += len;
  }
  return true;
}

void copyBytes(const uint8_t* b, size_t n, char* out, size_t outLen) { safe_text::copy(out, outLen, b, n); }

}  // namespace

void setUp() {}
void tearDown() {}

void test_plain_ascii_passes_through() {
  char out[33];
  const char* in = "Pixel Cafe";
  safe_text::copy(out, sizeof(out), reinterpret_cast<const uint8_t*>(in), strlen(in));
  TEST_ASSERT_EQUAL_STRING("Pixel Cafe", out);
}

void test_valid_utf8_is_kept() {
  char out[33];
  const char* in = "Caf\xC3\xA9 \xE2\x98\x95 \xF0\x9F\x93\xB6";  // "Café ☕ 📶"
  safe_text::copy(out, sizeof(out), reinterpret_cast<const uint8_t*>(in), strlen(in));
  TEST_ASSERT_EQUAL_STRING(in, out);
}

void test_latin1_byte_becomes_question_mark() {
  // An old router sending "Café" in Latin-1: 0xE9 alone isn't UTF-8.
  const uint8_t in[] = {'C', 'a', 'f', 0xE9};
  char out[33];
  copyBytes(in, sizeof(in), out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("Caf?", out);
}

void test_control_characters_replaced() {
  const uint8_t in[] = {'a', 0x07, 'b', 0x1B, 'c', 0x7F};
  char out[33];
  copyBytes(in, sizeof(in), out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("a?b?c?", out);
}

void test_bad_sequences_rejected() {
  char out[33];
  // Overlong '/', a UTF-16 surrogate half, above U+10FFFF, stray continuation, FF.
  const uint8_t overlong[] = {0xC0, 0xAF};
  copyBytes(overlong, sizeof(overlong), out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("??", out);
  const uint8_t surrogate[] = {0xED, 0xA0, 0x80};
  copyBytes(surrogate, sizeof(surrogate), out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("???", out);
  const uint8_t tooBig[] = {0xF4, 0x90, 0x80, 0x80};
  copyBytes(tooBig, sizeof(tooBig), out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("????", out);
  const uint8_t stray[] = {'x', 0x80, 'y', 0xFF};
  copyBytes(stray, sizeof(stray), out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("x?y?", out);
}

void test_character_cut_by_input_length() {
  // The element ends half-way through a 3-byte character.
  const uint8_t in[] = {'a', 0xE2, 0x98};
  char out[33];
  copyBytes(in, sizeof(in), out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("a??", out);
}

void test_output_never_ends_mid_character() {
  // "ab" + "é": a 4-byte buffer holds "ab" + NUL, not half of the é.
  const uint8_t in[] = {'a', 'b', 0xC3, 0xA9};
  char out[4];
  copyBytes(in, sizeof(in), out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("ab", out);
}

void test_zero_byte_ends_the_name() {
  const uint8_t in[] = {'a', 'b', 0x00, 'c'};
  char out[33];
  copyBytes(in, sizeof(in), out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("ab", out);
}

void test_trim_tail_drops_half_character() {
  char s[8] = {'a', 'b', static_cast<char>(0xE2), static_cast<char>(0x98), 0};
  safe_text::trimTail(s);
  TEST_ASSERT_EQUAL_STRING("ab", s);
  char whole[8] = "x\xC3\xA9";
  safe_text::trimTail(whole);
  TEST_ASSERT_EQUAL_STRING("x\xC3\xA9", whole);
  char ascii[8] = "abc";
  safe_text::trimTail(ascii);
  TEST_ASSERT_EQUAL_STRING("abc", ascii);
  char empty[2] = "";
  safe_text::trimTail(empty);
  TEST_ASSERT_EQUAL_STRING("", empty);
}

void test_random_bytes_always_give_valid_text() {
  srand(1234);
  uint8_t in[40];
  char out[33];
  for (int round = 0; round < 2000; ++round) {
    const size_t n = rand() % sizeof(in);
    for (size_t i = 0; i < n; ++i) in[i] = static_cast<uint8_t>(rand());
    const size_t outLen = 1 + rand() % sizeof(out);
    copyBytes(in, n, out, outLen);
    TEST_ASSERT_TRUE(strlen(out) < outLen);
    TEST_ASSERT_TRUE(validUtf8(out));
    for (const char* c = out; *c; ++c) {
      const uint8_t b = static_cast<uint8_t>(*c);
      TEST_ASSERT_FALSE(b < 0x20 || b == 0x7F);
    }
  }
}

int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_plain_ascii_passes_through);
  RUN_TEST(test_valid_utf8_is_kept);
  RUN_TEST(test_latin1_byte_becomes_question_mark);
  RUN_TEST(test_control_characters_replaced);
  RUN_TEST(test_bad_sequences_rejected);
  RUN_TEST(test_character_cut_by_input_length);
  RUN_TEST(test_output_never_ends_mid_character);
  RUN_TEST(test_zero_byte_ends_the_name);
  RUN_TEST(test_trim_tail_drops_half_character);
  RUN_TEST(test_random_bytes_always_give_valid_text);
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
