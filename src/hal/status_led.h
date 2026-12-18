// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// status_led.h: a tiny, non-blocking status LED.
//
// "Non-blocking" matters: the firmware will soon be serving a web UI and
// sniffing packets at the same time, so nothing may sit in delay(). Instead,
// loop() calls StatusLed::update() often, and the LED checks the clock to
// decide whether it is time to change.

#pragma once

#include <Arduino.h>

class StatusLed {
 public:
  enum class Pattern : uint8_t {
    Off,
    Heartbeat,  // idle and healthy: a short blink every 2 s
    Busy,       // a scan/task is running: steady fast blink
    Alert,      // monitor mode raised an alert: rapid double flash
    On,
  };

  void begin();
  void setPattern(Pattern p);
  Pattern pattern() const { return pattern_; }

  // Call this from loop() as often as you like; it returns immediately.
  void update();

  // "heartbeat" <-> Pattern::Heartbeat, for the JSON protocol.
  static const char* patternName(Pattern p);
  static bool patternFromName(const char* name, Pattern& out);

 private:
  void write(bool lit);

  Pattern pattern_ = Pattern::Off;
  uint32_t phaseStartMs_ = 0;
  bool lit_ = false;
};
