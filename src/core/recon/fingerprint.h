// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// fingerprint.h: how a trusted radio normally looks, and what changed
// ("What changed" alerts, step 1; spec in docs/what-changed.md).
//
// When you trust your router's radio, DeadPixel remembers a small
// fingerprint of it: its security, PMF, WPS, channel and country code. Later
// beacons are compared with that, so "your router dropped to weaker security"
// or "WPS got switched on" can be told apart from "nothing changed".
//
// Pure functions only (no Arduino, no radio), so the rules are unit-tested on
// the PC (test/common/test_fingerprint).

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace fp {

// Security bits, the same values as devices::kSec* (checked by a
// static_assert in trusted.cpp, which sees both).
enum : uint8_t {
  kOpen = 0, kWep = 1, kWpa = 2, kWpa2 = 4, kWpa3 = 8, kEnterprise = 16, kOwe = 32,
};

// Flag bits.
enum : uint8_t {
  kValid = 0x01,        // this record holds a real fingerprint
  kPmfRequired = 0x02,  // Protected Management Frames: required
  kPmfCapable = 0x04,   // ...or at least offered
  kWps = 0x08,          // WPS ("push a button to connect") on
};

constexpr uint8_t kVersion = 1;

// 8 bytes, saved as-is in NVS (one per trusted radio). Never reorder fields:
// boards updated from an older firmware read the old layout. `version` lets a
// future layout tell old records apart.
struct Fingerprint {
  uint8_t sec;         // security bits above
  uint8_t flags;       // flag bits above
  uint8_t channel;     // 1-14 (0 = unknown)
  char country[2];     // e.g. "GB" (0 0 = not sent)
  uint8_t reserved[2];
  uint8_t version;
};
static_assert(sizeof(Fingerprint) == 8, "Fingerprint is saved as 8 bytes");

Fingerprint make(uint8_t sec, bool pmfRequired, bool pmfCapable, bool wps, uint8_t channel,
                 const char* country);

inline bool valid(const Fingerprint& f) { return f.flags & kValid; }

// Same in every field the alerts look at.
bool same(const Fingerprint& a, const Fingerprint& b);

// How strong the security is, judged by the WEAKEST way in (a mixed
// WPA2/WPA3 network lets an attacker pick WPA2):
//   0 open, 1 WEP or OWE alone (encrypted, but anyone can join),
//   2 WPA (old, TKIP era), 3 WPA2, 4 WPA2/WPA3 mixed, 5 WPA3 only.
// Enterprise counts as the WPA version it runs on.
uint8_t secRank(uint8_t sec);

// Short label for notes: "WPA3", "WPA2/WPA3", "WPA2", "WPA", "WEP", "OWE",
// "open". "Enterprise" is added after it when set.
void secLabel(uint8_t sec, char* out, size_t len);

// What changed from `normal` to `now`: any of these bits.
enum : uint8_t {
  kSecDown = 0x01,   // weaker security, PMF required -> optional/off, or Enterprise -> password
  kSecUp = 0x02,     // stronger security
  kWpsOn = 0x04,     // WPS was off and is on
  kChannel = 0x08,   // moved channel
  kCountry = 0x10,   // country code changed
};
uint8_t compare(const Fingerprint& normal, const Fingerprint& now);

// "Seen in N beacons in a row" filter, so one odd frame never counts.
// feed() returns true once, on the beacon that makes `need` identical ones in
// a row; it stays quiet while the same value keeps coming.
struct Streak {
  Fingerprint value;
  uint8_t n;
};
bool feed(Streak& s, const Fingerprint& sample, uint8_t need);

// One plain-English line describing a change, e.g.
// "security dropped from WPA3 to WPA2/WPA3". `what` is ONE of the bits above.
void describe(uint8_t what, const Fingerprint& normal, const Fingerprint& now, char* out, size_t len);

}  // namespace fp
