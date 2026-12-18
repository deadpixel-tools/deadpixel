// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// fake.h: helpers for HOST-SIDE tests. The fakes in fakes.cpp replace the
// parts of the firmware that need real hardware (radio, NVS, WebSocket), so
// a test can:
//   - call any registered command exactly as a phone would:  fake::call()
//   - see every event the firmware emitted:                  fake::events()
//   - hand the WiFi tools a made-up 802.11 frame:            fake::feed()
//   - move the clock:                                        fake::advance()

#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include <string>
#include <vector>

#include "core/recon/sniffer.h"

namespace fake {

struct Result {
  bool ok = false;
  std::string error;  // set when !ok
  JsonDocument out;   // the command's "data" object
};

// Runs a registered command with params given as JSON text.
Result call(const char* command, const char* paramsJson = "{}");
bool hasCommand(const char* command);

struct Event {
  std::string name;
  std::string json;  // the event's data object, serialized
};
std::vector<Event>& events();
size_t countEvents(const char* name);
void clearEvents();

// Sniffer stand-in: running flag, last config, and delivery to consumers.
extern bool sniffRunning;
extern sniffer::Config sniffConfig;
extern uint8_t homeChannel;
void clearConsumers();
void feed(const sniffer::Frame& f);  // same path as sniffer::inject()

// Saved settings stand-in (config.h).
extern bool monitorOnBoot;

}  // namespace fake
