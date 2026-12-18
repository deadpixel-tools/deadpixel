// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// lan_watch.h: Stage 7 passive LAN discovery. While the board is on a
// network (station.h), list the devices on it from what they announce to
// everyone: ARP, DHCP, mDNS, SSDP and NetBIOS broadcasts (see lan_parse.h).
//
// Listen-only. Nothing here sends a packet: no ARP sweep, no port scan, no
// mDNS or SSDP queries. A quiet device that never broadcasts may not show
// up until it does; the ⓘ explains why. Active discovery is the separate,
// opt-in Network Check-up (docs/network-checkup.md).
//
// How the frames get here: the WiFi driver hands every received frame for
// the joined network to the network stack (lwIP) through the station
// interface's `input` function. start() puts a small hook in front of it:
// the hook takes a quick look (lan::interesting), copies the few frames we
// care about into a ring buffer, and passes EVERY frame on unchanged. The
// parsing and the table update happen later in loop() (update()), never
// inside the WiFi driver's task.
//
// The table holds board::kMaxLanHosts devices in RAM (32 on Base), keyed by
// MAC. When full, the device heard least recently is replaced. It is
// cleared when the board leaves the network.
//
// Commands:
//   lan.list  {"since": ms, "from": n}  devices changed since that board
//             time; 16 per page, then ask again with {"from": next}
//   lan.clear forget everything heard
// Events:
//   lan.new   {mac, ip, name, vendor, how}   a device seen for the first time

#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

namespace lan_watch {

void begin();
void start();   // station joined: install the hook, start a fresh table
void stop();    // station left: remove the hook, clear the table
void update();  // call from loop() while joined

// Network Check-up sweep: devices in the table, and whether one already
// has this IPv4 address (so the second pass asks only the quiet ones).
size_t hostTotal();
bool listening();  // the hook is in place (answers will be heard)
bool knows(const uint8_t ip[4]);
// Port check: the IPv4 addresses (host order) of the devices in the table,
// each once; returns how many were written (at most max).
size_t copyIps(uint32_t* out, size_t max);
// Check-up camera hint: what the table knows about `ip` (host order): the
// name, announcement and maker of every entry with that address, as one
// line of text (cut to fit). Returns its length, 0 if unknown.
size_t describe(uint32_t ip, char* out, size_t len);

// Check-up spoof hints (receive-only): a second MAC claimed the router's
// address since joining (router's first MAC, the other one, how many
// claims), and how many devices answered ARP for two addresses.
bool spoofHint(uint8_t routerMac[6], uint8_t otherMac[6], uint16_t& claims);
size_t twoIpCount();

// What changed ("These are all mine"): the MACs in the table; returns how
// many were written (at most max).
size_t copyMacs(uint8_t (*out)[6], size_t max);
// How many devices in the table are not on the normal-devices list.
size_t countNew();

// For net.status: {hosts, frames, dropped, listening}.
void fillCounts(JsonObject out);

}  // namespace lan_watch
