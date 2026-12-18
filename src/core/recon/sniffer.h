// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// sniffer.h: the passive sniffing framework (Stage 3).
//
// Puts the radio in promiscuous mode: it hands us every 802.11 frame it
// hears, not just ones addressed to us. Receive-only: promiscuous mode never
// transmits anything.
//
// Two jobs:
//  1. Counting. Every frame is counted by type and channel inside the
//     radio's callback (cheap, nothing is ever missed). See Counters.
//  2. Feeding tools. A short copy of each frame is queued and handed to
//     registered consumers from loop(), so tools (packet monitor now; probe
//     sniffer, beacon inspector, detectors later) never run inside the
//     radio's time-critical callback. If tools fall behind, frames are
//     dropped from the queue (and counted as drops), never from the counts.
//
// Channel hopping while the phone stays connected
// -----------------------------------------------
// The hotspot lives on one channel, and ESP-IDF forbids changing channel
// while a phone is connected to it. So instead of setting channels by hand,
// "sweep" mode runs short *passive scans* (which listen only) with
// promiscuous mode on, one channel per scan: visit a channel for dwell_ms
// (at most 400), come back to the hotspot's channel for 150 ms so the phone
// gets its beacons and the live feed, then visit the next channel. Scanning
// all 13 channels in one scan kept the radio away for seconds and made phones
// drop off. "channel" mode does the same on a single channel; on the
// hotspot's own channel no hopping is needed at all.

#pragma once

#include <Arduino.h>

#include <functional>

namespace sniffer {

constexpr uint8_t kChannels = 13;
// Bytes of each management frame handed to tools. Beacons carry their details
// (security, WPS, rates) in elements that often run past 256 bytes.
constexpr size_t kCaptureMax = 512;

enum class Kind : uint8_t { Mgmt, Ctrl, Data, Misc };

// 802.11 management frame subtypes (the ones we name).
enum MgmtSubtype : uint8_t {
  kAssocReq = 0, kAssocResp = 1, kReassocReq = 2, kReassocResp = 3,
  kProbeReq = 4, kProbeResp = 5, kBeacon = 8, kAtim = 9,
  kDisassoc = 10, kAuth = 11, kDeauth = 12, kAction = 13,
};

// A captured frame, as consumers see it.
struct Frame {
  uint32_t ms;        // millis() when received
  int8_t rssi;        // signal strength, dBm
  uint8_t channel;
  Kind kind;
  uint8_t subtype;    // 0-15, meaning depends on kind
  bool own;           // to/from DeadPixel's own hotspot
  uint16_t length;    // full frame length on air (without FCS)
  uint16_t captured;  // bytes in data[] (frames are truncated)
  uint8_t data[kCaptureMax];
};

// Running totals since boot (they only ever go up). Take two snapshots and
// subtract to get "per second" numbers.
struct Counters {
  uint32_t total;
  uint32_t own;                // frames involving our hotspot
  uint32_t mgmt[16];           // by management subtype
  uint32_t ctrl;
  uint32_t data;
  uint32_t misc;
  uint32_t perChannel[kChannels + 1];  // index = channel, 0 unused
  int32_t rssiSum;             // for average signal
  uint32_t queueDrops;         // frames tools didn't get (counts are intact)
};

struct Config {
  bool sweep = true;        // hop through all channels
  uint8_t channel = 1;      // used when sweep == false
  uint16_t dwellMs = 250;   // listening time per channel
};

using Consumer = std::function<void(const Frame&)>;

void begin();

// Tools register here once at startup. Consumers run in loop() context.
void addConsumer(Consumer consumer);

// Returns nullptr on success, or an error message.
const char* start(const Config& config);
void stop();
bool running();
const Config& config();

// The hotspot's channel (sweep mode returns here between channels).
uint8_t homeChannel();

void snapshot(Counters& out);

// Demo mode only: counts a made-up frame and hands it straight to the tools,
// exactly as if the radio had heard it. Call from loop() context. Nothing is
// transmitted; while demo mode is on the radio isn't listening at all.
void inject(const Frame& f);

// Call from loop(): keeps the sweep going and feeds queued frames to tools.
void update();

}  // namespace sniffer
