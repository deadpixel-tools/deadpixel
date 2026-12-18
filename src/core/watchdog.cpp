// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/watchdog.h"

#include <Arduino.h>
#include <esp_task_wdt.h>

#include "core/log.h"

namespace watchdog {
namespace {
bool on = false;
}

void begin() {
  // The task watchdog is already running (ESP-IDF watches the idle task
  // with a 5 s limit). In this ESP-IDF version a second init updates the
  // limit and keeps "restart on timeout" on.
  if (esp_task_wdt_init(kTimeoutS, true) != ESP_OK) {
    LOGW("wdt", "couldn't set the watchdog to %lu s", static_cast<unsigned long>(kTimeoutS));
  }
  enableLoopWDT();  // watch the loop task; the core feeds it before every loop()
  on = true;
  LOGI("wdt", "loop watchdog armed (%lu s)", static_cast<unsigned long>(kTimeoutS));
}

void feed() {
  if (on) esp_task_wdt_reset();
}

bool armed() { return on; }

}  // namespace watchdog
