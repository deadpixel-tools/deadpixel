// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// wallclock.h: the date and time, as told by the phone (Stage 8).
//
// The ESP32 has no clock battery, so after power-up it only knows how long
// it has been running (millis()). Saved history and exports need real dates,
// so the phone sends its own time (`time.set`) every time it connects, and
// the board keeps the difference. Without a phone since power-up, times stay
// "since boot" and synced() is false.
//
// Pure logic, no Arduino calls: the caller passes the current millis(), so
// the PC unit tests can drive it (test/common/test_wallclock).
//
// Named wallclock, not clock: C already has a function called clock().

#pragma once

#include <stdint.h>

namespace wallclock {

// Earliest and latest time accepted from a phone (2026-01-01 .. 2100-01-01),
// so a phone with a dead clock battery can't set the board to 1970.
constexpr uint32_t kMinEpoch = 1767225600UL;
constexpr uint32_t kMaxEpoch = 4102444800UL;

// Sets the time. `epoch` = seconds since 1970 (UTC), `tzMin` = the phone's
// offset from UTC in minutes (east positive, e.g. +60 for Paris in winter),
// `nowMs` = millis() at the moment the phone's time was read.
// Returns false (and changes nothing) if `epoch` is out of range.
bool set(uint32_t epoch, int16_t tzMin, uint32_t nowMs);

bool synced();

// Seconds since 1970 (UTC) at millis() == ms, or 0 if not synced.
uint32_t epochAt(uint32_t ms);

// Wall clock at millis() == 0, in milliseconds since 1970 (0 if not synced).
int64_t epochMsAtBoot();

// The phone's offset from UTC in minutes (0 until synced).
int16_t tzMinutes();

// Back to "not synced" (tests, demo mode).
void reset();

}  // namespace wallclock
