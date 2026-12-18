// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// core/web_guard.h: checks that stop OTHER web pages from using the board
// (review REVIEW001 #7). A phone on the hotspot often keeps mobile data, so
// a site it has open could try to reach http://192.168.4.1 from the side:
//
//   Cross-site WebSocket  a page on evil.example opens ws://192.168.4.1/ws.
//                         The browser sends Origin: http://evil.example,
//                         so originAllowed() refuses it.
//   DNS rebinding         evil.example's name is switched to 192.168.4.1,
//                         so the browser treats the board as evil.example.
//                         Requests then carry Host: evil.example, so
//                         hostAllowed() refuses them.
//   Anything else         the live link (/ws) and exports (/x/) also need
//                         the page token (GET /t). Another site can't read
//                         /t: browsers keep its answer from other origins.
//
// The token is one random value per power-up. Per phone would add nothing:
// anyone who can load the page can fetch /t. Its job is to stop requests
// that don't come from DeadPixel's own page.
//
// A missing Origin or Host is allowed. Browsers always send both, so only
// non-browser tools leave them out, and those already need the hotspot
// password (and the token).
//
// Header-only and free of Arduino calls: tests in test/common/test_web_guard.

#pragma once

#include <stddef.h>
#include <string.h>

namespace web_guard {

constexpr const char* kLocalName = "deadpixel.local";

namespace detail {

inline char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

// Does `s` (length n) equal `want`, ignoring case?
inline bool sameName(const char* s, size_t n, const char* want) {
  if (strlen(want) != n) return false;
  for (size_t i = 0; i < n; ++i) {
    if (lower(s[i]) != lower(want[i])) return false;
  }
  return true;
}

// "name" or "name:80" (also "name." with the DNS root dot) is the board.
inline bool isBoard(const char* host, size_t n, const char* apIp) {
  if (n >= 3 && strncmp(host + n - 3, ":80", 3) == 0) n -= 3;
  if (n && host[n - 1] == '.') --n;
  return sameName(host, n, kLocalName) || (apIp && *apIp && sameName(host, n, apIp));
}

}  // namespace detail

// Host header: the board's hotspot address or deadpixel.local (port 80
// optional). nullptr / "" (none sent) is allowed, see above.
inline bool hostAllowed(const char* host, const char* apIp) {
  if (!host || !*host) return true;
  return detail::isBoard(host, strlen(host), apIp);
}

// Origin header of a WebSocket upgrade: http:// + the board.
inline bool originAllowed(const char* origin, const char* apIp) {
  if (!origin || !*origin) return true;
  constexpr const char kHttp[] = "http://";
  constexpr size_t kLen = sizeof(kHttp) - 1;
  if (strncmp(origin, kHttp, kLen) != 0) return false;  // incl. "null" and https
  const char* host = origin + kLen;
  const size_t n = strlen(host);
  if (n == 0 || memchr(host, '/', n)) return false;
  return detail::isBoard(host, n, apIp);
}

// Saved data (review REVIEW001 #12): history files live under /d/ on the
// same LittleFS the page comes from, so the file server would hand them out
// raw, past the export filters. Refused always: a path whose first folder is
// "d", or with a "." / ".." segment (so "//d/...", "/./d/..." and
// "/img/../d/..." can't sneak past). History only leaves through /x/.
inline bool rawDataRefused(const char* path) {
  if (!path) return true;
  bool first = true;
  const char* p = path;
  while (*p) {
    while (*p == '/') ++p;
    if (!*p) break;
    const char* end = p;
    while (*end && *end != '/') ++end;
    const size_t n = static_cast<size_t>(end - p);
    if ((n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.')) return true;
    if (first && n == 1 && p[0] == 'd') return true;
    first = false;
    p = end;
  }
  return false;
}

// The token a request carries vs the board's. Compared in constant time,
// so timing doesn't give it away a character at a time.
inline bool tokenMatches(const char* given, const char* token) {
  if (!given || !token || !*token) return false;
  const size_t n = strlen(token);
  if (strlen(given) != n) return false;
  unsigned char diff = 0;
  for (size_t i = 0; i < n; ++i) diff |= static_cast<unsigned char>(given[i] ^ token[i]);
  return diff == 0;
}

}  // namespace web_guard
