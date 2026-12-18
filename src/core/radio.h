// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// radio.h: who gets the WiFi radio, decided in one place.
//
// The ESP32 has ONE 2.4 GHz radio. The hotspot always needs it, and several
// tools want it for themselves:
//
//   Scan     wifi.scan: the radio's scan engine visits every channel
//   Hunt     Hunt mode: the sniffer parked on one device's channel
//   Listen   the sniffer sweeping (packet monitor, Devices tab, monitor mode)
//   Station  (Stage 7) a link to an existing network (core/net/station.h)
//   Bluetooth  the passive BLE scan (only a holder when nothing WiFi is)
//
// Before this module, each tool checked the others by hand ("is a scan
// running?"), so the rules were spread over four files. Now a tool asks
// radio::request(); the answer comes from the table in radio.cpp, and the
// reason for a "no" is the message the phone shows.
//
// Who holds the radio is worked out fresh each time from the tools' own
// state (never stored), so it can't drift out of step with them.
//
// The hotspot's channel ("home") is also tracked here. Today it never
// changes, but in Stage 7 joining a network on another channel moves the
// hotspot with it (the ESP32's hotspot and station share one channel).
// radio::update() notices the move, logs it, tells phones (radio.state) and
// calls every onHomeChange() listener, so the sniffer's sweep comes home to
// the right channel.
//
// One radio mode at a time (Base boards). Bluetooth shares the antenna
// through ESP-IDF's coexistence time-slicing (see ble_scanner.h), but with
// WiFi listening, Bluetooth and phones loading the page all at once the
// board ran out of RAM and crashed (2026-12-04). So on boards without
// board::kRadioTogether the heavy modes take turns:
//   - starting WiFi listening (packet monitor, Devices, Hunt, monitor mode
//     switched on) stops the Bluetooth scan;
//   - starting the Bluetooth scan stops WiFi listening; monitor mode stays
//     on but waits, and resumes listening when Bluetooth stops;
//   - a WiFi scan (a few seconds) may run while Bluetooth listens.
// The tool that starts calls makeRoom(); the command's reply says what was
// paused ("paused": "bluetooth" | "wifi") so the phone can tell the user.
//   - joining a network (Stage 7) stops WiFi listening or Bluetooth; while
//     the board is on a network, WiFi listening, Hunt and Bluetooth are
//     REFUSED ("leave it first") rather than leaving the network by
//     surprise; monitor mode waits ("network"); a WiFi scan may still run.
//
// Page loads: while a phone is fetching the web page (index.html, app.js,
// fonts...), every sweep pass away from home slows the transfer, and with
// Bluetooth also taking turns on the antenna a page took 15-30 s and could
// arrive cut off. The web server calls holdHome() on each file request;
// the sniffer starts no new pass while the hold lasts (a pass already under
// way finishes, at most 400 ms). WebSocket traffic does not hold the radio,
// so a phone left open on Devices does not stop the sweep.
//
// Commands:
//   radio.status -> {holder, home, lendable, home_hold_ms, one_at_a_time,
//                    bluetooth}
// Events:
//   radio.state  (same fields; on any change of home channel)

#pragma once

#include <Arduino.h>

#include <functional>

namespace radio {

enum class User : uint8_t { None, Listen, Hunt, Scan, Station, Bluetooth };

const char* userName(User u);

void begin();
void update();  // call from loop()

// Who is using the radio right now.
User holder();

// May `who` take the radio now? nullptr = yes (the caller then stops any
// lower-priority holder itself, as before), else the reason it can't.
const char* request(User who);

// True on boards that run one heavy radio mode at a time (see above), except
// in demo mode, which doesn't use the radio.
bool oneAtATime();

// After request(who) said yes: stop whatever must give way to `who` on a
// one-at-a-time board. Returns what was paused ("bluetooth" or "wifi"), or
// nullptr if nothing was.
const char* makeRoom(User who);

// Is the Bluetooth scan keeping WiFi listening off right now?
bool bluetoothHolds();

// What keeps WiFi listening off right now on a one-at-a-time board:
// "network" (joined or joining), "bluetooth", or nullptr. Monitor mode waits
// for it instead of resuming.
const char* waitingFor();

// The hotspot's channel, 1-13 (read from the hotspot's own settings, not
// from wherever the radio happens to be tuned during a scan).
uint8_t homeChannel();

// Keep the radio on the hotspot's channel for the next `ms` (extends, never
// shortens, a hold already running). Safe to call from the web server's
// task.
void holdHome(uint32_t ms);

// Is a hold running? (Sniffer: don't start a pass away from home.)
bool homeHeld();

// Called (from loop()) when the hotspot's channel changes.
void onHomeChange(std::function<void(uint8_t from, uint8_t to)> fn);

}  // namespace radio
