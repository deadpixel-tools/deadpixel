// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// normal.h: "This is normal" for the WiFi around you ("What changed" step 2;
// spec in docs/what-changed.md).
//
// Tap "This is normal" on the Monitor tab's What changed card and DeadPixel
// remembers the networks it has heard (their BSSIDs, nothing else). After
// that, any network that is not on the list counts as "new nearby". That is
// a counter on the card, not an alert: a new neighbour's router, a phone
// hotspot or a car going past are all normal things to hear.
//
// Listen-only: the list is compared with what the sniffer already hears.
// Stored in NVS namespace `dp_norm`, key `aps` (6 bytes per network, up to
// board::kMaxAps), written only when you tap This is normal, Forget normal,
// or "That's fine" on a new network. Demo mode gets its own RAM-only list.
//
// Step 3, "normal devices": while the board is on your network, "These are
// all mine" (norm.set {lan: true}) remembers the MACs the passive LAN
// watcher has heard (NVS key `lan`, up to board::kMaxLanHosts, plus the
// network's name in `lan_ssid`: one list, for one network). After that a
// device that isn't on it gets a NEW tag on the Network tab and raises one
// info alert per join (`new_lan_device`). Also listen-only.
//
// Commands:
//   norm.set      remember the networks heard now as normal
//                 {lan: true}: the devices on the joined network instead
//   norm.forget   forget both lists ({lan: true}: only the devices)
//   norm.status   {from=0} -> {set, networks, new_count, new: [16 per page],
//                 next?, listening, waiting, trusted, changes}
//   norm.accept   {bssid}  "That's fine, update normal": a trusted radio's
//                 new look becomes its normal (trusted.h), or a new network
//                 joins the normal list
//                 {mac}  "Mine": a device on the joined network joins
//                 normal devices
// Event:
//   norm.changed  {set, networks, new_count}  when a count changes

#pragma once

#include <Arduino.h>

namespace normal {

void begin();

// The monitor's 2-second check (only while listening): recount new networks
// and tell phones if the count changed.
void check(uint32_t now);

// Demo mode: an empty RAM-only list (on), or the saved one again (off).
void useDemo(bool on);

// Is this BSSID on the normal list? (false while nothing is set)
bool known(const uint8_t bssid[6]);
bool isSet();
size_t newCount();

// Normal devices (step 3). lanIsNew: a list is set for the network the
// board is on, and `mac` isn't on it. onLanDevice: the LAN watcher heard a
// device for the first time since joining (raises the alert if it's new).
bool lanIsNew(const uint8_t mac[6]);
void onLanDevice(const uint8_t mac[6], const char* vendor);

}  // namespace normal
