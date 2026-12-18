// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// cyd28.h: 2.8" ESP32-2432S028 "CYD" (ILI9341 screen + XPT2046 touch). Base
// tier, same module as the DevKit. Only include this from hal/board.h.

#pragma once

#include "hal/boards/base_esp32.h"

namespace board {
constexpr const char* kLabel      = "CYD 2.8\"";
constexpr bool    kHasScreen      = true;
// An RGB LED on the back, each colour lit when its pin is LOW. The red pin is
// the status LED until Stage 9 adds colours.
constexpr bool    kLedIsRgb       = true;
constexpr uint8_t kLedPin         = 4;     // red
constexpr uint8_t kLedPinGreen    = 16;
constexpr uint8_t kLedPinBlue     = 17;
constexpr bool    kLedActiveLow   = true;
constexpr uint8_t kBootButtonPin  = 0;     // BOOT, pressed = LOW

// Screen: ILI9341, 320 x 240 in landscape, on the HSPI bus. Its data pins are
// TFT_eSPI build flags (platformio.ini, env:cyd28), because the library reads
// them at compile time. The backlight is a plain GPIO, dimmed with PWM.
constexpr uint16_t kScreenW       = 320;
constexpr uint16_t kScreenH       = 240;
constexpr uint8_t kBacklightPin   = 21;
// Colour inversion at first boot. The owner's board shows a photo negative
// without it; boards wired the other way flip it in More > Invert colours.
constexpr bool kScreenInvertDefault = true;

// Touch: XPT2046 resistive (pressure) touch on its own SPI bus (VSPI).
constexpr uint8_t kTouchClk       = 25;
constexpr uint8_t kTouchMosi      = 32;
constexpr uint8_t kTouchMiso      = 39;
constexpr uint8_t kTouchCs        = 33;
constexpr uint8_t kTouchIrq       = 36;
// Raw touch readings at the screen's edges (typical CYD values; a
// recalibrate screen can replace them later).
constexpr uint16_t kTouchXMin     = 200;
constexpr uint16_t kTouchXMax     = 3700;
constexpr uint16_t kTouchYMin     = 240;
constexpr uint16_t kTouchYMax     = 3800;
}  // namespace board
