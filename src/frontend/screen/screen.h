// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// screen.h: the CYD's touchscreen UI (Stage 9). Built only for boards with a
// screen (env:cyd28); the headless build links frontend/screen_none.cpp
// instead, so main.cpp calls these on every board.
//
// The screen is a view on the bus, like the phone: it reads the board's own
// tables for numbers (no JSON) and sends the same commands the phone does,
// so the radio rules (one radio mode at a time) apply unchanged.
//
// Memory: no frame buffer (a full 320 x 240 copy would need 150 KB). Each
// part of the screen is redrawn straight to the display, and only when what
// it shows has changed.

#pragma once

namespace screen {

// Early in setup(): screen + touch on, splash shown while the board boots.
void begin();

// From loop(): touch, screen-off timer, redraws of what changed.
void update();

}  // namespace screen
