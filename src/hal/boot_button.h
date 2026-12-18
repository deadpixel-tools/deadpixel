// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// boot_button.h: the board's BOOT button, read while the firmware runs.
//
// Both boards have a BOOT button on GPIO0 (see hal/board.h). Held while the
// board powers up, it starts the ROM's flashing mode; that's the ESP32's
// own behaviour and we don't touch it. Once DeadPixel is running, the pin is
// an ordinary input, so we use a long press as a "reset the hotspot
// password" gesture that works with no phone at all (for when the password
// is forgotten).
//
// Simple polling from loop() is enough: a human press lasts far longer than
// one loop pass, so no interrupt or debounce timer is needed. We only count
// a press that stays down the whole time.

#pragma once

#include <stdint.h>

namespace boot_button {

void begin();

// Call every loop(). Returns how long the button has been held down without
// a break, in ms (0 = not pressed).
uint32_t update();

}  // namespace boot_button
