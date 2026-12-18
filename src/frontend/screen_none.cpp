// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// screen_none.cpp: stand-in for boards without a screen (env:headless), so
// main.cpp can call screen::begin()/update() on every board. env:cyd28 leaves
// this file out and builds frontend/screen/ instead.

#include "frontend/screen/screen.h"

namespace screen {

void begin() {}
void update() {}

}  // namespace screen
