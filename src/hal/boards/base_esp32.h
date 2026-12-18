// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// base_esp32.h: what every Base-tier board can do (docs/boards.md).
//
// Base = the classic ESP32 (WROOM-32 module): WiFi 2.4 GHz, Bluetooth LE 4.2
// and Classic, about 320 KB of RAM, no PSRAM, 4 MB of flash. Both of today's
// boards (the headless DevKit and the 2.8" CYD) use this module, so their
// profiles include this file and add only their pins.
//
// Only include this from a board profile in src/hal/boards/.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace board {

// --- Capabilities -----------------------------------------------------------
// Feature code asks these questions ("can this board hear 5 GHz?"), never
// "which board is this?". A new board gets a feature by setting one flag.
constexpr const char* kTier       = "base";
constexpr bool kHasPsram          = false;  // extra memory chip for big lists
constexpr bool kHasClassicBt      = true;   // Classic Bluetooth (Stage 6b)
constexpr bool kHasBle5           = false;  // LE 5 extras (Coded PHY, ext. adverts)
constexpr bool kHas5GHz           = false;  // 5 GHz WiFi
constexpr bool kHas802154         = false;  // Zigbee/Thread radio
constexpr bool kHasNativeUsb      = false;  // USB without a CP210x driver
constexpr bool kHasStation        = true;   // can join a WiFi network (Stage 7)

// Can WiFi listening (packet monitor, Devices, monitor mode, Hunt) and the
// Bluetooth scan run at the same time? Not on Base: one radio and ~300 KB of
// RAM ran out of memory with both on and phones loading the page, so they
// take turns (radio::oneAtATime()). A Plus board may set this to true.
constexpr bool kRadioTogether     = false;

// --- Sizes ------------------------------------------------------------------
// Numbers the rest of the code uses instead of its own constants. Every table
// below is a fixed array in RAM, so on Base these are what fits next to the
// hotspot, the web server and the Bluetooth stack.
constexpr size_t kMaxAps          = 64;    // Devices: access points
constexpr size_t kMaxClients      = 128;   // Devices: phones/laptops etc.
constexpr size_t kMaxBle          = 64;    // Bluetooth devices
constexpr size_t kMaxScanResults  = 64;    // one WiFi scan's results
constexpr size_t kMaxAlerts       = 20;    // monitor alerts kept
constexpr size_t kFrameQueueBytes = 8 * 1024;  // sniffer -> loop() frame queue
constexpr size_t kMaxLanHosts     = 32;    // devices seen on a joined network (Stage 7)
constexpr size_t kLanQueueBytes   = 4 * 1024;  // LAN watcher hook -> loop() (only while joined)

// --- Saved data (Stage 8) ---------------------------------------------------
// Flash space for history and recordings, inside the LittleFS area that also
// holds the phone UI (~650 KB of the 1.6 MB). Caps, not reservations: each
// kind deletes its oldest file when it reaches its cap, and nothing is written
// while less than kFsReserveBytes would stay free, so the UI always fits.
constexpr size_t kHistoryBytes    = 384 * 1024;  // session history files
constexpr size_t kPcapBytes       = 256 * 1024;  // one PCAP recording
constexpr size_t kFsReserveBytes  = 96 * 1024;   // always left free

}  // namespace board
