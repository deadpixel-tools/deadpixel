// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// devices.h: the Stage 4 sniffing tools, built on one shared table of the
// radios heard nearby. It is fed by the sniffer (receive-only) and never
// transmits anything.
//
// From each captured frame it learns:
//   - Access points, from beacons and probe responses. The beacon's
//     "information elements" give the beacon inspector its details:
//     security (WEP/WPA/WPA2/WPA3/Enterprise), protected management frames,
//     WPS, data rates, 802.11n/ax, country, beacon interval.
//   - Clients (stations), from probe requests, association requests and data
//     frames.
//   - Probe sniffer: the network names each client asks for.
//   - Client map: which access point each client is talking to, from the
//     addresses in data and association frames.
//   - Hidden SSID reveal: a hidden network leaves its name out of beacons,
//     but the name appears in probe responses and association requests. When
//     one is heard, the name is filled in and a devices.reveal event goes out.
//
// Commands:
//   devices.list  {"since": ms, "from": n}  entries changed since that
//                                board time (0 = everything); includes "now".
//                                16 entries per page: ask again with
//                                {"from": next} until there is no "next".
//   devices.ap    {"bssid": "aa:bb:..."}  beacon inspector for one AP
//   devices.clear                forget everything heard so far
// Events:
//   devices.reveal {bssid, ssid, how}
//
// Everything lives in RAM and is cleared on reboot (history is Stage 8).
// When a table is full the device heard least recently is replaced.

#pragma once

#include <Arduino.h>

#include <functional>

#include "core/history/hist_rec.h"
#include "hal/board.h"

namespace devices {

// Table sizes come from the board profile (src/hal/boards/).
constexpr size_t kMaxAps = board::kMaxAps;
constexpr size_t kMaxClients = board::kMaxClients;
constexpr size_t kProbeSlots = 4;  // network names remembered per client

// Security bits for Ap::sec.
enum Sec : uint8_t {
  kSecWep = 1, kSecWpa = 2, kSecWpa2 = 4, kSecWpa3 = 8, kSecEnterprise = 16, kSecOwe = 32,
};

// How a hidden network's name was learned.
enum class Reveal : uint8_t { None, ProbeResponse, Association };

struct Ap {
  bool used;
  uint8_t bssid[6];
  char ssid[33];
  uint8_t ssidLen;      // length on air; hidden beacons may still leak it
  bool hidden;          // beacon left the name out
  Reveal revealed;
  uint8_t channel;
  int8_t rssi;          // last heard
  int8_t rssiBest;
  uint32_t firstMs, lastMs;
  uint32_t beacons;
  uint16_t intervalTu;  // beacon interval in time units (1.024 ms)
  uint8_t sec;          // Sec bits; 0 = open
  bool pmfCapable, pmfRequired;
  bool wps;
  bool ht, he;          // 802.11n / 802.11ax
  uint8_t maxRate;      // in 500 kb/s units
  char country[3];
  char vendor[24];      // looked up once, when first heard
  uint16_t hist;        // where its history record sits (core/history/hist_rec.h)
};

struct Client {
  bool used;
  uint8_t mac[6];
  bool linked;          // seen talking to an access point
  uint8_t bssid[6];
  uint8_t channel;      // where it was last heard transmitting (0 = not yet)
  int8_t rssi;
  uint32_t firstMs, lastMs;
  uint32_t frames;
  uint16_t probes;      // probe requests heard
  uint16_t wildcard;    // ...of which "any network?" (no name)
  uint8_t probedCount;  // names in probed[], up to kProbeSlots
  uint8_t probedNext;   // ring position once full
  char probed[kProbeSlots][33];
  char vendor[24];      // looked up once, when first heard
  uint16_t hist;        // where its history record sits (core/history/hist_rec.h)
};

// Registers commands and the sniffer consumer.
void begin();

// Hunt mode helper: the channel to listen on for `mac` (an access point's
// BSSID or a client's address). Returns 0 if we've never heard it.
// `isAp` says which table it was found in.
uint8_t channelOf(const uint8_t mac[6], bool& isAp);

// Forget everything heard (devices.clear; demo mode switching on or off).
void clear();

// Read-only access for the Stage 5 detectors (monitor.*).
const Ap* findAccessPoint(const uint8_t bssid[6]);
void forEachAp(const std::function<void(const Ap&)>& fn);

// How many access points and clients are in the table right now (for the
// CYD screen's counters; cheaper than building a JSON reply).
void counts(size_t& aps, size_t& clients);

// Clients seen talking to this access point.
uint16_t clientsOf(const uint8_t bssid[6]);

// Stage 8 history: calls fn(record, slot) for every access point and client
// in the table, with the record filled in. The history module decides what
// to write and updates `slot`. Runs in loop().
void histCollect(const std::function<void(hist::Rec&, uint16_t& slot)>& fn);

}  // namespace devices
