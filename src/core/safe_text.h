// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// safe_text.h: turns a name heard over the air (a WiFi network name, a
// Bluetooth device name) into text that is safe to send to the phone.
//
// Why: network and Bluetooth names are just bytes. Most are UTF-8 text, but
// old routers use other encodings and anyone can broadcast garbage on
// purpose. The phone's live link is a WebSocket, and a browser MUST close a
// WebSocket that carries text which isn't valid UTF-8. So one odd name in a
// reply, an event or a log line would knock the phone off (and keep it off,
// since the reconnect "hello" carries the recent log).
//
// copy() keeps every valid UTF-8 character, replaces anything else (broken
// sequences, control characters) with '?', stops at a zero byte, and never
// cuts a multi-byte character in half when the output is too small.
//
// Header-only and pure (no Arduino), so the host unit tests can use it.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace safe_text {

// Length of the valid UTF-8 character at p (at most `left` bytes there), or
// 0 if the bytes there aren't one. Rejects overlong forms, UTF-16 surrogate
// halves and anything above U+10FFFF, like browsers do.
inline size_t utf8Len(const uint8_t* p, size_t left) {
  const uint8_t c = p[0];
  if (c < 0x80) return 1;
  size_t n;
  uint8_t lo = 0x80, hi = 0xBF;  // allowed range of the second byte
  if (c >= 0xC2 && c <= 0xDF) {
    n = 2;
  } else if (c >= 0xE0 && c <= 0xEF) {
    n = 3;
    if (c == 0xE0) lo = 0xA0;  // overlong
    if (c == 0xED) hi = 0x9F;  // surrogates
  } else if (c >= 0xF0 && c <= 0xF4) {
    n = 4;
    if (c == 0xF0) lo = 0x90;  // overlong
    if (c == 0xF4) hi = 0x8F;  // above U+10FFFF
  } else {
    return 0;  // stray continuation byte, C0/C1, F5-FF
  }
  if (n > left) return 0;  // cut short
  if (p[1] < lo || p[1] > hi) return 0;
  for (size_t i = 2; i < n; ++i) {
    if ((p[i] & 0xC0) != 0x80) return 0;
  }
  return n;
}

// Copies at most n bytes of src into out (outLen bytes, always
// NUL-terminated when outLen > 0). Returns the length written.
inline size_t copy(char* out, size_t outLen, const uint8_t* src, size_t n) {
  if (!outLen) return 0;
  size_t i = 0, j = 0;
  while (i < n && src[i] != 0) {
    const size_t len = utf8Len(src + i, n - i);
    if (len == 1 && (src[i] < 0x20 || src[i] == 0x7F)) {
      if (j + 1 >= outLen) break;
      out[j++] = '?';  // control character
      i += 1;
    } else if (len == 0) {
      if (j + 1 >= outLen) break;
      out[j++] = '?';  // not valid UTF-8: one '?' per bad byte
      i += 1;
    } else {
      if (j + len >= outLen) break;  // whole character or nothing
      for (size_t k = 0; k < len; ++k) out[j++] = static_cast<char>(src[i + k]);
      i += len;
    }
  }
  out[j] = '\0';
  return j;
}

// After snprintf()/strlcpy() cut a string to fit a buffer, the last
// character may be left half there. Drops such a broken tail.
inline void trimTail(char* s) {
  size_t n = 0;
  while (s[n]) ++n;
  size_t start = n;  // where the last character begins
  while (start > 0 && (static_cast<uint8_t>(s[start - 1]) & 0xC0) == 0x80 && n - start < 3) --start;
  if (start == 0) return;
  --start;
  const uint8_t lead = static_cast<uint8_t>(s[start]);
  if (lead < 0x80) return;  // plain ASCII last: nothing cut
  if (utf8Len(reinterpret_cast<const uint8_t*>(s + start), n - start) != n - start) s[start] = '\0';
}

}  // namespace safe_text
