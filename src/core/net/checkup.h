// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// checkup.h: the Network Check-up (docs/network-checkup.md).
//
// DeadPixel is passive by default. The check-up is the one opt-in mode that
// sends traffic to devices on a network you joined (Part B: device sweep
// and a short port check), behind a safety gate. Parts:
//
//   Part A, "over the air" (checkup.air): a report card for the joined
//     network from what the board already knows: the router's encryption and
//     WPS (from the connection itself), the signal, how crowded its channel
//     was in the last WiFi scan, and DeadPixel alerts that name it. Sends
//     nothing, so it needs no switch and no permission.
//
//   The gate for Part B:
//     - Settings switch "Network Check-up" (NVS key `chk_on` in namespace
//       `deadpixel`), OFF by default. The phone shows the warning text before
//       turning it on.
//     - A per-network permission, "I own this network or have permission to
//       test it", saved by network name + router BSSID (NVS namespace
//       `dp_chk`, up to kMaxConsents). A different network, or the same name
//       from a different router, asks again. Only while joined, never in
//       demo mode.
//   Part B, step 1, the device sweep (checkup.start {lan: true}): ACTIVE.
//     Asks every address of the board's own subnet (capped at the /24
//     around it) "who has this address?" (ARP, through net_probe.h, the
//     only sender), one question per 25 ms, then the quiet ones once more;
//     about 15 s for a home network. Answers land in lan_watch's device
//     list. Runs only through the gate above, re-checked before every
//     question.
//   Part B, step 2, the port check (checkup.start {ports: true}, usually
//     with lan: true so the sweep runs first): ACTIVE. For every device in
//     lan_watch's list, a TCP connect-and-close on the short fixed list in
//     chk::kPorts (checkup_rules.h), at most chk::kMaxInFlight at once, a
//     new one at most every 25 ms, 800 ms to answer. Nothing is sent over a
//     connection. Open ports are kept (max 64) until the next port check or
//     until the board leaves the network.
//   `net.bruteforce`, `net.exploit` and `net.mitm` are reserved in bus.cpp
//   and always refused.
//
// Commands:
//   checkup.status               -> {enabled, joined, ssid, bssid, consent,
//                                    consents, max_consents, lan_ready,
//                                    running}
//   checkup.enable  {on}         switch the mode on/off (keeps permissions)
//   checkup.consent {ok}         save (ok=true) or remove the permission for
//                                the joined network; needs the mode on
//   checkup.consent.clear        forget every saved permission
//   checkup.start   {lan, ports} device sweep and/or port check (ACTIVE;
//                                needs the gate)
//   checkup.stop                 stop the sweep / port check now
//   checkup.ports   {from}       open ports found: {total, ports: [{ip, port,
//                                service, key, sev, gateway?}], next?, full?}
//   checkup.summary              port check grades: {checked, complete,
//                                running, grade?, worst?, devices: [{ip,
//                                grade, worst, open, gateway?}]} (devices
//                                with something open; the rest are an A)
//   checkup.air                  Part A report for the joined network:
//                                {ssid, bssid, channel, rssi, security,
//                                 grade, worst, rows: [{check, sev, key,
//                                 title, value}], scan_age_s}
// Events:
//   checkup.state     (same fields as checkup.status, on every change)
//   checkup.progress  {running, phase, sent, total, found, capped
//                      [, checked, ports_total, open]} each second
//   checkup.port      one open port, as in checkup.ports, when found
//   checkup.done      {sent, found, took_s, capped [, checked, ports_total,
//                      open, open_full?, grade, devices_checked,
//                      devices_open], stopped?}

#pragma once

#include <Arduino.h>

namespace checkup {

constexpr size_t kMaxConsents = 8;

void begin();   // after config::begin()
void update();  // call from loop(): runs the device sweep one step at a time

// Mode switched on AND permission saved for the network joined right now.
// What Part B will check before it sends anything.
bool allowedHere();

}  // namespace checkup
