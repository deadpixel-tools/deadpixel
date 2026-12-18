// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// wifi_ap.h: the board's own WiFi hotspot (SoftAP), which the phone joins.
//
// SSID: "DeadPixel-XXXX" (last 4 hex digits of the MAC, so two boards in one
// room don't clash). Password: the documented default "deadpixel" until the
// user picks their own in Settings (see core/config.h). The password itself
// is never logged: the log reaches phones and could end up in a screen
// recording, so it only says whether the default is still in use.
//
// The phone then opens http://192.168.4.1 (or http://deadpixel.local).
//
// Decision (CLAUDE.md): SoftAP + STA. The radio runs in WIFI_AP_STA mode
// from Stage 2 because scanning needs the station interface; the station
// starts joining existing networks in Stage 7.
//
// Scanning shares the one radio with the hotspot: while a scan hops through
// channels the phone's connection may pause for a moment. That's expected.

#pragma once

#include <Arduino.h>
#include <IPAddress.h>

namespace wifi_ap {

bool begin();

const String& ssid();
IPAddress ip();

// Phones/laptops currently joined to the hotspot.
uint8_t stationCount();

// "deadpixel.local" (mDNS). The mDNS responder answers on EVERY interface
// that has an address, so while the board is on someone's network (Stage 7)
// it would announce itself there too, and DeadPixel promises to send
// nothing on a joined network. station.cpp switches it off before it starts
// joining and back on once it has left; the phone still reaches the board
// at http://192.168.4.1 meanwhile.
void setMdns(bool on);

}  // namespace wifi_ap
