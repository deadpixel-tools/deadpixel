// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// station.h: Stage 7, joining an existing WiFi network ("station mode")
// while the board's own hotspot stays up for the phone.
//
// How it works, in plain words:
//   - The ESP32 has one radio, so its hotspot and its link to your network
//     must use the SAME channel. When the board joins a network on another
//     channel, the hotspot moves to that channel too. Phones usually follow
//     within a few seconds; some drop off and rejoin. The phone UI warns
//     before joining. radio.cpp notices the move and tells the sniffer.
//   - Joining is a "heavy" radio mode. On Base boards (one radio mode at a
//     time, radio.h) joining stops WiFi listening and the Bluetooth scan,
//     and while the board is on a network those can't start: the phone
//     says "leave the network first". A WiFi scan may still run.
//   - Once joined, lan_watch.h listens to what devices on the network
//     announce (ARP, DHCP, mDNS, SSDP, NetBIOS). Passive: the board itself
//     only does what any device does to join (associate, get an address by
//     DHCP). No port scans, no probes.
//   - The web UI only answers on the hotspot. Requests reaching the board
//     over the joined network are closed (web_server.cpp), so nobody else
//     on that network can drive the board.
//
// The password:
//   - Saved (if the user ticks "remember", and only once joining worked) in
//     its own NVS namespace,
//     `dp_net`, and never logged, never sent to the phone (replies only say
//     whether a password is saved), never in hello/sys.info.
//   - ESP-IDF's own copy of station settings is turned off
//     (WiFi.persistent(false) in wifi_ap.cpp), so the password exists in one
//     place only and "Forget" really removes it.
//   - NVS is not encrypted on these boards (that needs flash encryption,
//     which would stop USB re-flashing). Someone holding the board with a
//     USB cable could read it out. The ⓘ says so; "Forget" erases it.
//
// Commands:
//   net.status                       -> state (below)
//   net.join  {ssid, pass?, bssid?, channel?, save=true, auto=true}
//                                     pass omitted + same SSID saved = use the
//                                     saved password. bssid/channel (from a
//                                     scan result) make joining faster.
//   net.leave                        disconnect (keeps the saved network)
//   net.forget                       disconnect and erase the saved network
//   net.auto  {on}                   rejoin the saved network at power-up
// Events:
//   net.state  (same fields as net.status, on every change)
//
// State fields: state "off" | "joining" | "joined" | "failed", ssid,
// bssid, channel, rssi, ip, gateway, netmask, dns, since_s, error, attempt,
// saved {ssid, auto} or null, home (hotspot channel), lan (lan_watch counts).

#pragma once

#include <Arduino.h>

namespace station {

void begin();   // after radio::begin(); may rejoin the saved network
void update();  // call from loop()

// Joined or trying to join: holds the radio (radio::holder() == Station).
bool active();
// Has an address on the network.
bool joined();

// Leave (called by demo mode, which must not touch real networks). Keeps the
// saved network. Safe to call when not joined.
void leave(const char* why);

// For the CYD screen: the state as net.status reports it, without JSON.
// Never includes the password.
struct View {
  const char* state;   // "off" | "joining" | "joined" | "failed"
  char ssid[33];       // the network joined or being joined
  const char* error;   // why the last attempt failed, "" if none
  int8_t rssi;         // joined only
  uint8_t channel;     // joined only
  uint32_t ip;         // joined only, network byte order as IPAddress keeps it
  uint32_t sinceS;     // joined (or started joining) this long ago
  uint8_t attempt;
  uint32_t retryS;     // seconds to the next try, 0 = not waiting
  bool saved;          // a network is saved on the board
  char savedSsid[33];
  bool autoJoin;       // rejoin the saved network at power-up
};
void view(View& out);

}  // namespace station
