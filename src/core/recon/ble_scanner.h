// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// ble_scanner.h: Stage 6, passive Bluetooth Low Energy scanning.
//
// PASSIVE ONLY. A BLE scan can be "active" (the scanner sends a SCAN_REQ to
// each device to ask for more data, so the device learns a scanner is near)
// or "passive" (it only listens to advertisements). DeadPixel scans
// passively: the radio never transmits, never connects, never pairs. Like
// active WiFi scanning, an active BLE scan would only ever be an explicit,
// documented opt-in; it is not built.
//
// How it works:
//  - The ESP32 has one 2.4 GHz radio for WiFi and Bluetooth. ESP-IDF's
//    "coexistence" time-slices it, so the hotspot (and the WiFi sniffer)
//    keep working while BLE listens. The scan listens 50 ms out of every
//    100 ms to leave WiFi room.
//  - The Bluetooth stack is NimBLE, a small BLE-only stack, built as an
//    "observer" (listen-only: advertising and connecting are compiled out).
//    ESP-IDF's bigger Bluedroid stack didn't fit in RAM next to the hotspot
//    and web server. NimBLE starts when you press Start. On boards that run
//    one radio mode at a time it shuts down again on Stop (see bringDown in
//    ble_scanner.cpp), handing its ~33 KB of RAM back.
//  - One radio mode at a time (Base boards): Start stops WiFi listening
//    (monitor mode waits), and starting WiFi listening stops this scan. A
//    WiFi scan (a few seconds) runs alongside it.
//  - Each advertisement is copied out of the Bluetooth task into a queue;
//    loop() parses it (ble_adv.*) into a table of up to 64 devices in RAM,
//    which clears on reboot (like the WiFi device list until Stage 8).
//  - Tracker groundwork: for every tracker we keep "with you for", how long
//    it has been heard without a gap of 5 minutes or more. A tracker that
//    is away from its owner ("separated") and stays with you for 10 minutes
//    raises a monitor alert ("Tracker travelling with you").
//  - Demo mode: the radio is never started. Instead demo mode's synthetic
//    radio (demo_ble.*) feeds made-up advertisements through inject(), so
//    the list shows invented devices with random addresses only.
//
// Commands:
//   ble.start    -> {..., paused?}     start listening (passive); "paused":
//                                      "wifi" if WiFi listening had to stop
//   ble.stop
//   ble.status   -> {running, demo, devices, trackers, adverts, drops, ...}
//   ble.list     {since=0, from=0} -> {now, evicted, devices:[...], next?}
//                (changed since; 16 per page, ask again with {from: next})
//   ble.clear                          forget every device heard
// Events:
//   ble.state    {running, demo, ...}  (same as ble.status)

#pragma once

#include <Arduino.h>

#include <functional>

#include "core/history/hist_rec.h"
#include "core/recon/ble_adv.h"

namespace ble {

void begin();
void update();  // call from loop()

bool running();

// Devices in the table right now (for the CYD screen's counter).
size_t deviceCount();

// For the CYD screen: one device as the table holds it. The pointers point
// into the table, so use them straight away (from loop(), like the table
// itself is updated) and don't keep them.
struct Seen {
  uint8_t addr[6];
  bool random;
  int8_t rssi;
  uint32_t first, last;  // millis()
  uint32_t withYouMs;    // trackers: heard without a 5-minute gap for this long
  ble_adv::Kind kind;
  ble_adv::TrackerState tracker;
  const char* name;      // "" if it sent none
  const char* maker;     // from the address prefix, "" if unknown
  const char* company;   // from the manufacturer data, "" if none / unknown
};

// Calls fn(addr, rssi) for every device in the table.
void forEachDevice(void (*fn)(const uint8_t addr[6], int8_t rssi));

// Fills `out` for the device with this address; false if it is not (or no
// longer) in the table.
bool findDevice(const uint8_t addr[6], Seen& out);

// Stage 8 history: calls fn(record, slot) for every device in the table
// (see devices::histCollect). Runs in loop().
void histCollect(const std::function<void(hist::Rec&, uint16_t& slot)>& fn);

// Stop the scan (radio::makeRoom calls this when WiFi listening starts on a
// one-radio-mode-at-a-time board).
void stop();

// Forget every device (demo mode switching calls this too).
void clear();

// Demo mode switched: stops a real scan and clears the list, so real
// addresses never show next to (or after) made-up ones.
void demoSwitched();

// Hands one made-up advertisement to the scanner as if the radio heard it
// (demo mode only). `random` = random address type; `connectable` = the
// device accepts connections; `data` = advertising payload (AD structures).
void inject(const uint8_t addr[6], bool random, bool connectable, int8_t rssi, const uint8_t* data,
            size_t len);

}  // namespace ble
