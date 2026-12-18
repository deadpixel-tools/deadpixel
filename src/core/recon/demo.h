// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// demo.h: demo mode, a made-up WiFi world for screen recordings and
// classrooms.
//
// Why: the real lists show the names (SSIDs) and addresses (BSSIDs) of the
// networks around you. Those are public on wardriving maps, so a video of
// them can give away where it was filmed. Demo mode swaps every list for a
// convincing but invented neighbourhood, so the UI can be shown anywhere.
//
// How it works ("synthetic radio"):
//  - While demo mode is on, the sniffer never switches on promiscuous mode
//    and the scanner never scans. The radio does nothing but run DeadPixel's
//    own hotspot. Nothing real is heard, so nothing real can leak.
//  - Instead, this module builds 802.11 frames in RAM (beacons, probe
//    requests and responses, data frames, and now and then a scripted
//    "attack") and hands them to the same tools a real frame would reach,
//    through sniffer::inject(). So the device list, beacon inspector, packet
//    monitor, Hunt mode and the detectors all run their real code on fake
//    input, and demo alerts come from the real detectors.
//  - These frames never go near the radio: nothing is transmitted, no fake
//    beacons are broadcast. Only the phone sees the made-up world.
//  - Every address is "locally administered" (second-lowest bit of the first
//    byte set), which no manufacturer ever burns into hardware, and new ones
//    are drawn at random each time demo mode starts. Maker names are
//    invented too.
//  - Nicknames and trusted networks get a separate in-RAM list while demo
//    mode is on, so your real ones (which hold real addresses) stay hidden
//    and untouched. The log history sent to phones starts afresh.
//  - The phone shows a DEMO badge the whole time.
//
// The on/off setting is saved (NVS key "demo"), so a reboot in the middle of
// a recording stays in demo mode instead of showing the real neighbourhood.
//
// Commands:
//   demo.set     {"on": bool, "scenes": bool?}  scenes = scripted attacks
//   demo.status  -> {on, scenes, clock_s}
// Event:
//   demo.state   {on, scenes}

#pragma once

#include <Arduino.h>

#include <functional>

namespace demo {

void begin();   // after names::begin() and trusted::begin()
void update();  // call from loop(), before sniffer::update()

bool enabled();

// Invented maker name for a demo address, written into out. Returns false
// (and writes nothing) for addresses that are not part of the demo world.
bool vendorOf(const uint8_t mac[6], char* out, size_t len);

// The made-up board MAC shown on the phone instead of the real one.
const char* boardMac();

// What a WiFi scan would find right now (wifi.scan in demo mode).
struct ScanAp {
  uint8_t bssid[6];
  const char* ssid;  // "" for a hidden network
  uint8_t channel;
  int8_t rssi;
  uint8_t sec;       // devices::Sec bits, 0 = open
  bool n;            // 802.11n
  const char* vendor;
};
void forEachScanAp(const std::function<void(const ScanAp&)>& fn);

}  // namespace demo
