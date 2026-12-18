// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "hal/status_led.h"

#include "hal/board.h"

namespace {

// Each pattern is a repeating cycle of (on time, off time) steps in ms.
struct Step {
  uint16_t onMs;
  uint16_t offMs;
};

constexpr Step kHeartbeat[] = {{60, 1940}};
constexpr Step kBusy[] = {{150, 150}};
constexpr Step kAlert[] = {{80, 80}, {80, 560}};

}  // namespace

void StatusLed::begin() {
  pinMode(board::kLedPin, OUTPUT);
  if (board::kLedIsRgb) {
    // Keep the other two colours of the RGB LED dark.
    pinMode(board::kLedPinGreen, OUTPUT);
    pinMode(board::kLedPinBlue, OUTPUT);
    digitalWrite(board::kLedPinGreen, board::kLedActiveLow ? HIGH : LOW);
    digitalWrite(board::kLedPinBlue, board::kLedActiveLow ? HIGH : LOW);
  }
  write(false);
}

void StatusLed::setPattern(Pattern p) {
  if (p == pattern_) return;
  pattern_ = p;
  phaseStartMs_ = millis();
  update();
}

void StatusLed::update() {
  const Step* steps = nullptr;
  size_t count = 0;

  switch (pattern_) {
    case Pattern::Off:
      write(false);
      return;
    case Pattern::On:
      write(true);
      return;
    case Pattern::Heartbeat:
      steps = kHeartbeat;
      count = sizeof(kHeartbeat) / sizeof(kHeartbeat[0]);
      break;
    case Pattern::Busy:
      steps = kBusy;
      count = sizeof(kBusy) / sizeof(kBusy[0]);
      break;
    case Pattern::Alert:
      steps = kAlert;
      count = sizeof(kAlert) / sizeof(kAlert[0]);
      break;
  }

  // Work out where we are inside the repeating cycle.
  uint32_t cycleMs = 0;
  for (size_t i = 0; i < count; ++i) cycleMs += steps[i].onMs + steps[i].offMs;

  // Unsigned subtraction stays correct when millis() wraps after ~49 days.
  uint32_t t = (millis() - phaseStartMs_) % cycleMs;
  for (size_t i = 0; i < count; ++i) {
    if (t < steps[i].onMs) {
      write(true);
      return;
    }
    t -= steps[i].onMs;
    if (t < steps[i].offMs) {
      write(false);
      return;
    }
    t -= steps[i].offMs;
  }
}

namespace {
struct PatternName {
  StatusLed::Pattern pattern;
  const char* name;
};
constexpr PatternName kNames[] = {
    {StatusLed::Pattern::Off, "off"},
    {StatusLed::Pattern::On, "on"},
    {StatusLed::Pattern::Heartbeat, "heartbeat"},
    {StatusLed::Pattern::Busy, "busy"},
    {StatusLed::Pattern::Alert, "alert"},
};
}  // namespace

const char* StatusLed::patternName(Pattern p) {
  for (const auto& n : kNames) {
    if (n.pattern == p) return n.name;
  }
  return "off";
}

bool StatusLed::patternFromName(const char* name, Pattern& out) {
  for (const auto& n : kNames) {
    if (strcmp(n.name, name) == 0) {
      out = n.pattern;
      return true;
    }
  }
  return false;
}

void StatusLed::write(bool lit) {
  if (lit == lit_) return;
  lit_ = lit;
  const bool level = board::kLedActiveLow ? !lit : lit;
  digitalWrite(board::kLedPin, level ? HIGH : LOW);
}
