// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "hal/boot_button.h"

#include <Arduino.h>

#include "hal/board.h"

namespace boot_button {
namespace {

uint32_t downSinceMs = 0;
bool down = false;

}  // namespace

void begin() {
  // The DevKit and the CYD both have a pull-up resistor on GPIO0 already;
  // the internal one just makes sure an unplugged pin reads "not pressed".
  pinMode(board::kBootButtonPin, INPUT_PULLUP);
}

uint32_t update() {
  const bool pressed = digitalRead(board::kBootButtonPin) == LOW;
  const uint32_t now = millis();
  if (!pressed) {
    down = false;
    return 0;
  }
  if (!down) {
    down = true;
    downSinceMs = now;
  }
  const uint32_t held = now - downSinceMs;
  return held ? held : 1;
}

}  // namespace boot_button
