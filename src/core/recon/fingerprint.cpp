// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/fingerprint.h"

#include <stdio.h>
#include <string.h>

namespace fp {

Fingerprint make(uint8_t sec, bool pmfRequired, bool pmfCapable, bool wps, uint8_t channel,
                 const char* country) {
  Fingerprint f;
  memset(&f, 0, sizeof(f));
  f.sec = sec;
  f.flags = kValid;
  // PMF lives in the RSN element: without WPA2/WPA3/OWE it means nothing, and
  // the device table keeps the last value it saw, so drop it here.
  if (sec & (kWpa2 | kWpa3 | kOwe)) {
    if (pmfRequired) f.flags |= kPmfRequired;
    if (pmfCapable || pmfRequired) f.flags |= kPmfCapable;
  }
  if (wps) f.flags |= kWps;
  f.channel = channel;
  if (country && country[0] && country[1]) {
    f.country[0] = country[0];
    f.country[1] = country[1];
  }
  f.version = kVersion;
  return f;
}

bool same(const Fingerprint& a, const Fingerprint& b) {
  return a.sec == b.sec && a.flags == b.flags && a.channel == b.channel &&
         a.country[0] == b.country[0] && a.country[1] == b.country[1];
}

uint8_t secRank(uint8_t sec) {
  if (sec & kWep) return 1;
  if (sec & kWpa) return 2;  // WPA/WPA2 mixed: an attacker picks WPA
  const bool w2 = sec & kWpa2, w3 = sec & kWpa3;
  if (w2 && w3) return 4;
  if (w3) return 5;
  if (w2) return 3;
  if (sec & kOwe) return 1;
  return 0;
}

void secLabel(uint8_t sec, char* out, size_t len) {
  const char* base;
  if (sec & kWep) base = "WEP";
  else if (sec & kWpa) base = (sec & kWpa2) ? "WPA/WPA2" : "WPA";
  else if ((sec & kWpa2) && (sec & kWpa3)) base = "WPA2/WPA3";
  else if (sec & kWpa3) base = "WPA3";
  else if (sec & kWpa2) base = "WPA2";
  else if (sec & kOwe) base = "OWE";
  else base = "open";
  snprintf(out, len, "%s%s", base, (sec & kEnterprise) ? " Enterprise" : "");
}

uint8_t compare(const Fingerprint& normal, const Fingerprint& now) {
  if (!valid(normal) || !valid(now)) return 0;
  uint8_t out = 0;
  const uint8_t rn = secRank(normal.sec), rc = secRank(now.sec);
  const bool pmfWas = normal.flags & kPmfRequired, pmfNow = now.flags & kPmfRequired;
  const bool entWas = normal.sec & kEnterprise, entNow = now.sec & kEnterprise;
  if (rc < rn) out |= kSecDown;
  else if (rc > rn) out |= kSecUp;
  else if ((pmfWas && !pmfNow) || (entWas && !entNow)) out |= kSecDown;
  else if ((!pmfWas && pmfNow) || (!entWas && entNow)) out |= kSecUp;
  if (!(normal.flags & kWps) && (now.flags & kWps)) out |= kWpsOn;
  if (normal.channel && now.channel && normal.channel != now.channel) out |= kChannel;
  if (normal.country[0] && now.country[0] &&
      (normal.country[0] != now.country[0] || normal.country[1] != now.country[1])) {
    out |= kCountry;
  }
  return out;
}

bool feed(Streak& s, const Fingerprint& sample, uint8_t need) {
  if (s.n && same(s.value, sample)) {
    if (s.n < 255) s.n++;
  } else {
    s.value = sample;
    s.n = 1;
  }
  return s.n == need;
}

void describe(uint8_t what, const Fingerprint& normal, const Fingerprint& now, char* out, size_t len) {
  char was[24], is[24];
  secLabel(normal.sec, was, sizeof(was));
  secLabel(now.sec, is, sizeof(is));
  const bool rankMoved = secRank(normal.sec) != secRank(now.sec);
  switch (what) {
    case kSecDown:
      if (rankMoved) snprintf(out, len, "security dropped from %s to %s", was, is);
      else if ((normal.sec & kEnterprise) && !(now.sec & kEnterprise))
        snprintf(out, len, "switched from Enterprise logins to one shared password (%s)", is);
      else snprintf(out, len, "%s, but management-frame protection (PMF) is no longer required", is);
      break;
    case kSecUp:
      if (rankMoved) snprintf(out, len, "security went up from %s to %s", was, is);
      else if (!(normal.sec & kEnterprise) && (now.sec & kEnterprise))
        snprintf(out, len, "switched to Enterprise logins (%s)", is);
      else snprintf(out, len, "%s, and management-frame protection (PMF) is now required", is);
      break;
    case kWpsOn:
      snprintf(out, len, "WPS (push-button connect) was off and is now on");
      break;
    case kChannel:
      snprintf(out, len, "moved from channel %u to %u. Routers on \"auto channel\" do this by themselves",
               normal.channel, now.channel);
      break;
    case kCountry:
      snprintf(out, len, "country code changed from %c%c to %c%c", normal.country[0], normal.country[1],
               now.country[0], now.country[1]);
      break;
    default:
      if (len) out[0] = '\0';
  }
}

}  // namespace fp
