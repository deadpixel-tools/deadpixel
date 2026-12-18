// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// headless.h: ESP32-WROOM-32 DevKit (CP2102 USB). Base tier; the phone web UI
// is the whole interface. Only include this from hal/board.h.

#pragma once

#include "hal/boards/base_esp32.h"

namespace board {
constexpr const char* kLabel      = "Headless";  // shown in the phone's header
constexpr bool    kHasScreen      = false;
// A single blue LED on GPIO2, lit when the pin is HIGH.
constexpr bool    kLedIsRgb       = false;
constexpr uint8_t kLedPin         = 2;
constexpr uint8_t kLedPinGreen    = 0xFF;  // not fitted
constexpr uint8_t kLedPinBlue     = 0xFF;  // not fitted
constexpr bool    kLedActiveLow   = false;
constexpr uint8_t kBootButtonPin  = 0;     // BOOT, pressed = LOW
}  // namespace board
