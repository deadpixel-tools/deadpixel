// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/wallclock.h"

namespace wallclock {
namespace {
bool isSynced = false;
// Wall-clock time in milliseconds at millis() == 0. 64-bit: epoch * 1000
// doesn't fit in 32 bits.
int64_t epochMsAtBoot_ = 0;
int16_t tz = 0;
}  // namespace

bool set(uint32_t epoch, int16_t tzMin, uint32_t nowMs) {
  if (epoch < kMinEpoch || epoch > kMaxEpoch) return false;
  // Clamp the offset to real-world zones (UTC-12 .. UTC+14).
  if (tzMin < -12 * 60 || tzMin > 14 * 60) tzMin = 0;
  epochMsAtBoot_ = static_cast<int64_t>(epoch) * 1000 - nowMs;
  tz = tzMin;
  isSynced = true;
  return true;
}

bool synced() { return isSynced; }

uint32_t epochAt(uint32_t ms) {
  if (!isSynced) return 0;
  return static_cast<uint32_t>((epochMsAtBoot_ + ms) / 1000);
}

int64_t epochMsAtBoot() { return isSynced ? epochMsAtBoot_ : 0; }

int16_t tzMinutes() { return isSynced ? tz : 0; }

void reset() {
  isSynced = false;
  epochMsAtBoot_ = 0;
  tz = 0;
}

}  // namespace wallclock
