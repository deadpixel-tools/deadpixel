// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// wifi_scanner.h: the AP scanner and channel occupancy meter (Stage 2).
//
// Commands (see core/bus.h for the protocol):
//   wifi.scan       {"passive": true, "dwell_ms": 150}
//                   Starts a scan and answers straight away with
//                   {"started": true}. Results arrive later as an event.
//   wifi.scan.last  Returns the most recent results again.
//
// Events:
//   wifi.scan.state   {"running": true|false, "passive": bool}
//   wifi.scan.result  {"aps": [...], "channels": [...], "took_ms", ...}
//
// Passive vs active: a passive scan only LISTENS for the beacons access
// points broadcast about ten times a second, and transmits nothing. That's
// the default, in keeping with DeadPixel's passive-only design. An active
// scan also sends probe requests (the same "who's there?" every phone sends),
// which is quicker and finds a few more networks.
//
// Channel occupancy here is built from the scan: how many networks sit on or
// overlap each 2.4 GHz channel, and how loud they are. Real airtime
// measurement needs promiscuous mode and arrives with Stage 3.

#pragma once

#include <stdint.h>

#include "hal/status_led.h"

namespace wifi_scanner {

void begin(StatusLed& led);

// Call from loop(): notices when a running scan has finished.
void update();

bool running();

// Network Check-up: how many networks in the last scan sit on or overlap
// `channel` (closer than 5 channels), not counting ones named `ownSsid`.
// -1 when there is no scan younger than maxAgeMs.
int neighbours(uint8_t channel, const char* ownSsid, uint32_t maxAgeMs);

// For the CYD screen's network picker: the last results, strongest first,
// read straight from the list (from loop(), like the scanner itself).
// scanCount() bumps with every finished scan; ageMs is 0 if never scanned.
struct Seen {
  uint8_t bssid[6];
  char ssid[33];  // "" for a hidden network
  uint8_t channel;
  int8_t rssi;
  bool open;      // no password
};
uint16_t scanCount();
uint32_t resultsAgeMs();
size_t resultCount();
bool resultAt(size_t i, Seen& out);

// Forgets the last results (demo mode switching on or off).
void clearResults();

}  // namespace wifi_scanner
