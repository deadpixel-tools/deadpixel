// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// Arduino.h for HOST-SIDE tests only (pio test -e native).
//
// The real firmware is built against the ESP32 Arduino core. To test its pure
// logic on a PC, this file stands in for the handful of Arduino pieces that
// logic touches: millis() (a clock the test controls), String, Serial, and a
// few C helpers. It is never part of a firmware build.

#pragma once

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>

// ---------------------------------------------------------------------------
// Clock: tests move time forward by hand, so time-window logic is exact.
// ---------------------------------------------------------------------------
namespace fake {
extern uint32_t nowMs;
inline void setMillis(uint32_t ms) { nowMs = ms; }
inline void advance(uint32_t ms) { nowMs += ms; }
}  // namespace fake

inline uint32_t millis() { return fake::nowMs; }
inline void delay(uint32_t ms) { fake::nowMs += ms; }

// ---------------------------------------------------------------------------
// strlcpy: in BSD/macOS and glibc >= 2.38, but not in older glibc or MinGW.
// ---------------------------------------------------------------------------
#if !defined(__APPLE__) && !(defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 38)))
inline size_t strlcpy(char* dst, const char* src, size_t size) {
  const size_t len = strlen(src);
  if (size) {
    const size_t n = len >= size ? size - 1 : len;
    memcpy(dst, src, n);
    dst[n] = '\0';
  }
  return len;
}
#endif

template <typename T, typename L, typename H>
inline T constrain(T v, L lo, H hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

// ---------------------------------------------------------------------------
// String: just enough of Arduino's String for the code under test.
// ---------------------------------------------------------------------------
class String : public std::string {
 public:
  String() = default;
  String(const char* s) : std::string(s ? s : "") {}
  String(const std::string& s) : std::string(s) {}
  int indexOf(const char* s) const {
    const size_t at = find(s);
    return at == npos ? -1 : static_cast<int>(at);
  }
};

// ---------------------------------------------------------------------------
// Serial: output goes nowhere (tests check behaviour, not log text).
// ---------------------------------------------------------------------------
struct FakeSerial {
  int printf(const char*, ...) { return 0; }
  size_t print(const char*) { return 0; }
  size_t print(const String&) { return 0; }
  size_t println(const char* = "") { return 0; }
  size_t println(const String&) { return 0; }
};
extern FakeSerial Serial;
