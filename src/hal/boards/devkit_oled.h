// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// devkit_oled.h: the headless ESP32-WROOM-32 DevKit with a small 0.96"
// I2C OLED (128 x 64, SSD1306, 4 pins: GND VDD SCK SDA) added. Same board
// as headless.h; the phone is still the full tool, the OLED is for a quick
// glance. Only include this from hal/board.h.
//
// Wiring (DevKit pin <- OLED pin):
//   GND <- GND,  3V3 <- VDD (not 5V),  GPIO22 <- SCK,  GPIO21 <- SDA
// GPIO21/22 are the ESP32's usual I2C pins, and nothing else in the
// firmware uses them on this board.

#pragma once

#include "hal/boards/base_esp32.h"

namespace board {
constexpr const char* kLabel      = "DevKit + OLED";  // shown in the phone's header
constexpr bool    kHasScreen      = true;
// A single blue LED on GPIO2, lit when the pin is HIGH (same as headless).
constexpr bool    kLedIsRgb       = false;
constexpr uint8_t kLedPin         = 2;
constexpr uint8_t kLedPinGreen    = 0xFF;  // not fitted
constexpr uint8_t kLedPinBlue     = 0xFF;  // not fitted
constexpr bool    kLedActiveLow   = false;
constexpr uint8_t kBootButtonPin  = 0;     // BOOT, pressed = LOW

// OLED on I2C. 0x3C is the address almost every 0.96" module ships with
// (a few use 0x3D; the boot log lists what answered).
constexpr uint16_t kScreenW       = 128;
constexpr uint16_t kScreenH       = 64;
constexpr uint8_t kOledSda        = 21;
constexpr uint8_t kOledScl        = 22;
constexpr uint8_t kOledAddr       = 0x3C;
// Most 4-pin 0.96" modules use the SSD1306 chip. Some (often sold as 1.3")
// use the look-alike SH1106; on those an SSD1306 build shows the picture
// shifted with a strip of noise at one edge. Set this to true for them.
constexpr bool    kOledSh1106     = false;
}  // namespace board
