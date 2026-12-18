// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// fakes.cpp: HOST-SIDE stand-ins for the modules the code under test talks
// to. Included once by each native test file (after the real sources), so
// every test binary links exactly one copy. Behaviour mirrors the real
// modules' contracts (see their headers); hardware parts do nothing.

#include <WiFi.h>
#include <Preferences.h>

#include <map>

#include "core/bus.h"
#include "core/config.h"
#include "core/log.h"
#include "core/radio.h"
#include "core/recon/demo.h"
#include "core/recon/hunt.h"
#include "core/recon/oui.h"
#include "core/recon/packet_monitor.h"
#include "core/recon/sniffer.h"
#include "core/recon/wifi_scanner.h"
#include "fake.h"
#include "hal/status_led.h"
#include "transport/web_server.h"

namespace fake {
uint32_t nowMs = 1000000;  // start well away from 0, like a board that's been up a while
bool sniffRunning = false;
sniffer::Config sniffConfig;
uint8_t homeChannel = 6;
bool monitorOnBoot = false;

PrefStore& prefStore() {
  static PrefStore store;
  return store;
}

namespace {
std::map<std::string, bus::Handler>& handlers() {
  static std::map<std::string, bus::Handler> h;
  return h;
}
std::vector<sniffer::Consumer>& consumers() {
  static std::vector<sniffer::Consumer> c;
  return c;
}
}  // namespace

Result call(const char* command, const char* paramsJson) {
  Result r;
  auto it = handlers().find(command);
  if (it == handlers().end()) {
    r.error = "unknown command";
    return r;
  }
  JsonDocument params;
  deserializeJson(params, paramsJson);
  JsonObject out = r.out.to<JsonObject>();
  const char* err = it->second(params.as<JsonVariantConst>(), out);
  r.ok = err == nullptr;
  if (err) r.error = err;
  return r;
}

bool hasCommand(const char* command) { return handlers().count(command) != 0; }

std::vector<Event>& events() {
  static std::vector<Event> e;
  return e;
}

size_t countEvents(const char* name) {
  size_t n = 0;
  for (const Event& e : events()) if (e.name == name) n++;
  return n;
}

void clearEvents() { events().clear(); }

void clearConsumers() { consumers().clear(); }

void feed(const sniffer::Frame& f) {
  for (auto& c : consumers()) c(f);
}

}  // namespace fake

FakeSerial Serial;
FakeWiFi WiFi;

// ---------------------------------------------------------------------------
// bus: commands go into a map; events are recorded for the tests to inspect.
// ---------------------------------------------------------------------------
namespace bus {
void begin() {}
void registerCommand(const char* name, const char*, Handler handler) {
  fake::handlers()[name] = handler;
}
void listCommands(JsonArray out) {
  for (auto& kv : fake::handlers()) out.add<JsonObject>()["name"] = kv.first;
}
void addSink(Sink) {}
bool submit(uint32_t, const char*, size_t) { return true; }
void process() {}
void emit(const char* event, const std::function<void(JsonObject)>& fill) {
  JsonDocument doc;
  fill(doc.to<JsonObject>());
  fake::Event e;
  e.name = event;
  serializeJson(doc, e.json);
  fake::events().push_back(e);
}
}  // namespace bus

// ---------------------------------------------------------------------------
// The rest: hardware-facing modules reduced to their observable contract.
// ---------------------------------------------------------------------------
namespace config {
void begin() {}
String apPassword() { return String("not-a-real-password"); }
bool apPasswordIsDefault() { return false; }
bool hotspotLocked() { return false; }
bool monitorOnBoot() { return fake::monitorOnBoot; }
void setMonitorOnBoot(bool on) { fake::monitorOnBoot = on; }
bool demo() { return false; }
void setDemo(bool) {}
}  // namespace config

namespace dplog {
void begin() {}
void write(Level, const char*, const char*, ...) {}
uint32_t forEachSince(uint32_t afterSeq, const std::function<void(const Line&)>&) { return afterSeq; }
const char* levelName(Level) { return "info"; }
void startFresh() {}
}  // namespace dplog

namespace sniffer {
void begin() {}
void addConsumer(Consumer consumer) { fake::consumers().push_back(consumer); }
const char* start(const Config& config) {
  fake::sniffConfig = config;
  fake::sniffRunning = true;
  return nullptr;
}
void stop() { fake::sniffRunning = false; }
bool running() { return fake::sniffRunning; }
const Config& config() { return fake::sniffConfig; }
uint8_t homeChannel() { return fake::homeChannel; }
void snapshot(Counters& out) { memset(&out, 0, sizeof(out)); }
void inject(const Frame& f) { fake::feed(f); }
void update() {}
}  // namespace sniffer

namespace hunt {
void begin() {}
void update() {}
bool active() { return false; }
}  // namespace hunt

namespace packet_monitor {
void begin(StatusLed&) {}
void update() {}
void announceState() {}
}  // namespace packet_monitor

// One radio mode at a time: nothing else is running in these tests.
namespace radio {
const char* makeRoom(User) { return nullptr; }
bool bluetoothHolds() { return false; }
const char* waitingFor() { return nullptr; }
}  // namespace radio

namespace wifi_scanner {
void begin(StatusLed&) {}
void update() {}
bool running() { return false; }
void clearResults() {}
}  // namespace wifi_scanner

namespace web_server {
void begin() {}
void update() {}
size_t clientCount() { return 0; }
uint32_t discards() { return 0; }
}  // namespace web_server

namespace oui {
void begin() {}
bool available() { return false; }
bool lookup(const uint8_t*, char* out, size_t outLen) {
  if (outLen) out[0] = '\0';
  return false;
}
}  // namespace oui

namespace demo {
void begin() {}
void update() {}
bool enabled() { return false; }
bool vendorOf(const uint8_t*, char*, size_t) { return false; }
const char* boardMac() { return "02:00:00:00:00:00"; }
void forEachScanAp(const std::function<void(const ScanAp&)>&) {}
}  // namespace demo

void StatusLed::begin() {}
void StatusLed::setPattern(Pattern p) { pattern_ = p; }
void StatusLed::update() {}
void StatusLed::write(bool) {}
const char* StatusLed::patternName(Pattern p) {
  switch (p) {
    case Pattern::Off: return "off";
    case Pattern::Heartbeat: return "heartbeat";
    case Pattern::Busy: return "busy";
    case Pattern::Alert: return "alert";
    case Pattern::On: return "on";
  }
  return "off";
}
bool StatusLed::patternFromName(const char*, Pattern&) { return false; }
