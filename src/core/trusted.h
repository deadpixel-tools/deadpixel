// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// trusted.h: the access points you have told DeadPixel are yours (Stage 5).
//
// The rogue-AP detector needs to know what "normal" looks like. You trust
// your router's radio once (tap it on the Devices tab, "Trust this network");
// from then on, any OTHER radio broadcasting the same network name is flagged.
// A network name alone proves nothing (anyone can copy it); the BSSID is
// what tells two radios apart.
//
// Stored as one small blob in NVS (flash), like nicknames.
//
// Commands:
//   trust.add     {"bssid": "aa:bb:..."}  remembers that radio and its name
//   trust.remove  {"bssid": "aa:bb:..."}
//   trust.list    -> {"trusted": [{"bssid", "ssid", "normal"?}, ...], "max": 16}
// Event:
//   trust.changed {bssid, ssid, trusted}
//
// "What changed" (docs/what-changed.md, step 1): each trusted radio also has
// a fingerprint of how it normally looks (security, PMF, WPS, channel,
// country; see fingerprint.h), taken when you trust it and saved under key
// `fp` next to the list. The device table hands every beacon of a trusted
// radio to onBeacon(); a look seen in 3 beacons in a row becomes "seen now",
// and the monitor's 2-second check compares it with normal. Radios trusted
// before this existed get their fingerprint from their first steady beacons
// (saved once). Nothing is written to flash except on your tap and that once.

#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include "core/recon/fingerprint.h"

namespace trusted {

constexpr size_t kMax = 16;

void begin();

// Demo mode: switch to (and empty) a separate in-RAM list, or back to the
// saved one. demoAdd() fills the demo list; it is never saved.
void useDemo(bool on);
void demoAdd(const uint8_t bssid[6], const char* ssid);

// Is this exact radio one you trusted?
bool hasBssid(const uint8_t bssid[6]);

// Is this network name one of yours (any trusted radio uses it)?
bool hasSsid(const char* ssid);

// Does `bssid` look like a sibling of a trusted radio with this name (same
// maker prefix)? Routers and mesh kits often run several radios whose
// addresses differ only in the last digits.
bool sameMaker(const char* ssid, const uint8_t bssid[6]);

// --- What changed ------------------------------------------------------------
// Called by the device table for every beacon (cheap when nothing is
// trusted). `sample` is how this one beacon looks.
void onBeacon(const uint8_t bssid[6], const fp::Fingerprint& sample, uint32_t now);

// For the monitor's check: trusted radio i (0..size()-1), its normal look and
// how it looked when last heard steadily (seen is not valid until then).
struct Watch {
  uint8_t bssid[6];
  const char* ssid;
  fp::Fingerprint normal;
  fp::Fingerprint seen;
  uint32_t seenMs;
};
size_t size();
bool watch(size_t i, Watch& out);

// "That's fine, update normal" for a trusted radio: how it looks now becomes
// its normal (saved). Error text, or nullptr. Fills {bssid, normal}.
const char* accept(const uint8_t bssid[6], JsonObject out);

// Beacon inspector: adds "normal" {sec, pmf, wps, ch, country} and "changed"
// [...] when `bssid` is a trusted radio with a fingerprint.
void fillNormal(const uint8_t bssid[6], JsonObject out);

}  // namespace trusted
