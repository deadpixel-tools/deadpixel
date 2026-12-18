// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// core/watchdog.h: the loop watchdog (review REVIEW001 #9).
//
// The board is meant to sit out of sight. If loop() ever hangs (a stuck
// flash write, a network wait that never ends), the hotspot would stay up
// while nothing works. So the loop task is watched: if one pass of loop()
// takes longer than kTimeoutS, the chip restarts by itself, and the next
// boot reports "froze, restarted by the watchdog" (sys.info reset_reason,
// Settings → Telemetry).
//
// The Arduino core feeds the watchdog before every loop() pass. Work that
// can run long inside ONE pass (big flash jobs: history save, clear, test
// exports) calls feed() as it goes, so a slow-but-working job never trips it.

#pragma once

#include <stdint.h>

namespace watchdog {

constexpr uint32_t kTimeoutS = 10;

// Arms it. Call once, at the end of setup() (setup itself may be slow).
void begin();

// "Still working": call inside long loops that run within one loop() pass.
// Safe to call before begin() and from host tests.
void feed();

// true once begin() armed it.
bool armed();

}  // namespace watchdog
