// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// packet_monitor.h: the first tool built on the sniffer (Stage 3).
//
// Commands:
//   sniff.start   {"mode": "sweep"|"channel", "channel": 6, "dwell_ms": 250}
//   sniff.stop
//   sniff.status  current mode and totals
//
// Event, once a second while sniffing:
//   sniff.stats   frames/sec by type and channel, devices heard, drops...
//
// Frames to or from DeadPixel's own hotspot (your phone talking to the
// board) are counted separately as "own" and left out of the other numbers,
// so the monitor shows the air around you, not itself.

#pragma once

#include "hal/status_led.h"

namespace packet_monitor {

void begin(StatusLed& led);

// Call from loop(): sends the stats event every second while sniffing.
void update();

// Tells phones the sniffer's mode/channel changed (sniff.state event). Other
// tools that move the sniffer, like Hunt mode, call this.
void announceState();

// Stop listening because another radio mode is starting (radio::makeRoom,
// one radio mode at a time): restores the LED and tells phones.
void yieldRadio();

}  // namespace packet_monitor
