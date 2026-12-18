// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "transport/serial_console.h"

#include <Arduino.h>

#include "core/lockout.h"
#include "core/bus.h"
#include "core/log.h"

namespace serial_console {
namespace {

// WebSocket client ids count up from 1, so this one can't collide.
constexpr uint32_t kSerialClientId = lockout::kSerialClientId;  // wired: trusted while locked

char line[512];
size_t len = 0;
bool overflow = false;
bool echoEvents = false;

}  // namespace

void begin() {
  bus::addSink([](uint32_t clientId, const String& json) {
    if (clientId == kSerialClientId) {
      Serial.print("<< ");
      Serial.println(json);
    } else if (clientId == 0 && echoEvents &&
               json.indexOf("\"event\":\"log\"") < 0 &&
               json.indexOf("\"event\":\"telemetry\"") < 0) {
      // Events, minus log lines (already printed) and telemetry (noise).
      Serial.print("<* ");
      Serial.println(json);
    }
  });

  bus::registerCommand("console.events",
                       "Echo events on the serial console {on=true}",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         echoEvents = params["on"] | true;
                         out["on"] = echoEvents;
                         return nullptr;
                       });
}

void update() {
  while (Serial.available()) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\r') continue;
    if (c != '\n') {
      if (len < sizeof(line) - 1) {
        line[len++] = c;
      } else {
        overflow = true;
      }
      continue;
    }
    // End of line.
    if (overflow) {
      LOGW("serial", "line too long, ignored");
    } else if (len > 0 && line[0] == '{') {
      if (!bus::submit(kSerialClientId, line, len)) {
        LOGW("serial", "bus busy, command dropped");
      }
    }
    len = 0;
    overflow = false;
  }
}

}  // namespace serial_console
