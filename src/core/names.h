// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// names.h: nicknames you give devices and networks ("Mum's iPad",
// "Lab router"), saved on the board so every phone that connects sees them.
//
// Keyed by MAC address (a network's BSSID, or a device's address). Phones
// that use private addresses keep one stable address per network they join,
// so a nickname follows that phone on that network; when it probes for WiFi
// with a fresh random address, the nickname can't follow (see the "nickname"
// explanation in learn.json).
//
// Stored as one small blob in NVS (flash), loaded into RAM at boot.
//
// Commands:
//   names.set   {"mac": "aa:bb:cc:dd:ee:ff", "name": "Lab router"}  ("" removes)
//   names.list  -> {"names": [{"mac", "name"}, ...], "max": 64}
// Event:
//   names.changed {mac, name}

#pragma once

#include <Arduino.h>

namespace names {

constexpr size_t kMax = 64;
constexpr size_t kNameMax = 24;  // characters (bytes) per nickname

void begin();

// Demo mode: switch to (and empty) a separate in-RAM list, or back to the
// saved one. demoAdd() fills the demo list; it is never saved.
void useDemo(bool on);
void demoAdd(const uint8_t mac[6], const char* name);

// The nickname for `mac`, or nullptr.
const char* get(const uint8_t mac[6]);

}  // namespace names
