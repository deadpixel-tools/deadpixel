// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// system_info.h: facts about the running board (chip, flash, memory, MAC).
//
// Lives in core/ because both the serial boot banner and the phone's
// telemetry view report the same information.

#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

namespace sysinfo {

// Prints the boot banner: name, version, board, chip and memory details.
void printBanner(Print& out);

// Writes the static facts (firmware, board, chip, flash, MAC) as JSON.
void fillStatic(JsonObject out);

// Writes what this board can do (`caps`, from its profile in src/hal/boards/):
// tier, capability flags and table sizes. Part of fillStatic, so both hello
// and sys.info carry it; the phone shows or hides controls from it.
void fillCaps(JsonObject out);

// Writes the changing facts (uptime, heap) as JSON.
void fillDynamic(JsonObject out);

// Samples the biggest free block a few times a second (call from loop()),
// so heap_largest_min catches dips between telemetry ticks. The ESP32 keeps
// the lowest *free* total for us (heap_min) but not the lowest biggest
// block, which is what decides whether a big reply or a WiFi buffer fits.
void update();

}  // namespace sysinfo
