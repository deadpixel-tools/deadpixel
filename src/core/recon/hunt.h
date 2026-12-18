// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// hunt.h: Hunt mode (Stage 4b). Pick one device or network, and the phone
// shows a big live signal meter so you can walk towards it ("warmer, colder").
//
// Receive-only, like everything in the sniffer: DeadPixel parks its listening
// on the target's channel and reports how loud the target's own frames are.
// It never transmits anything to the target.
//
// How it works:
//  - hunt.start looks up the target's channel (an access point's beacon
//    channel; for a client, its access point's channel, or else where it was
//    last heard) and restarts the sniffer on that one channel.
//  - Every 250 ms a hunt.rssi event carries the strongest signal heard from
//    the target in that window (absent if it said nothing).
//  - hunt.stop puts the sniffer back the way it was (sweeping, or off).
//
// Commands:
//   hunt.start  {"mac": "aa:bb:cc:dd:ee:ff"} -> {mac, ch, ap}
//   hunt.stop
//   hunt.status -> {active, mac, ch, ap}
// Events:
//   hunt.rssi   {rssi?, best, frames, ch, quiet_ms}
//   hunt.state  {active, mac?, ch?, ap?}

#pragma once

#include <stdint.h>

namespace hunt {

void begin();
void update();  // call from loop()
bool active();  // a hunt is running (it owns the sniffer's channel)

// The device being hunted. Returns false (out untouched) when no hunt runs.
bool targetMac(uint8_t out[6]);

}  // namespace hunt
