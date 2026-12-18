// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// DeadPixel firmware entry point.
//
// Layout (see docs/handoff.md, "Build targets & shared architecture"):
//   core/       recon engine (core/recon/), command/event bus, protocol, storage, config
//   transport/  how commands reach us: SoftAP + web server + WebSocket
//   frontend/   views on the bus: phone web UI (data/), CYD screen (Stage 9)
//   hal/        board differences: pins, status LED, storage, display
//
// main.cpp stays thin: it wires the layers together and runs the loop.

#include <Arduino.h>

#include "core/watchdog.h"
#include "core/bus.h"
#include "core/config.h"
#include "core/history/history.h"
#include "core/log.h"
#include "core/names.h"
#include "core/net/checkup.h"
#include "core/net/lan_watch.h"
#include "core/net/station.h"
#include "core/radio.h"
#include "core/recon/ble_scanner.h"
#include "core/recon/demo.h"
#include "core/recon/devices.h"
#include "core/recon/hunt.h"
#include "core/recon/monitor.h"
#include "core/recon/oui.h"
#include "core/recon/packet_monitor.h"
#include "core/recon/sniffer.h"
#include "core/recon/wifi_scanner.h"
#include "core/system_commands.h"
#include "core/storage_commands.h"
#include "core/system_info.h"
#include "core/recon/normal.h"
#include "core/trusted.h"
#include "frontend/screen/screen.h"
#include "hal/status_led.h"
#include "hal/storage.h"
#include "transport/serial_console.h"
#include "transport/web_server.h"
#include "transport/wifi_ap.h"

namespace {

StatusLed statusLed;

constexpr uint32_t kTelemetryMs = 2000;
uint32_t lastTelemetryMs = 0;
uint32_t lastLogSeqSent = 0;

// Live numbers for the phone's dashboard, every couple of seconds.
void sendTelemetry() {
  bus::emit("telemetry", [](JsonObject d) {
    sysinfo::fillDynamic(d);
    d["clients"] = web_server::clientCount();
    d["stations"] = wifi_ap::stationCount();
    d["led"] = StatusLed::patternName(statusLed.pattern());
    d["alert_unread"] = monitor::unreadCount();
    d["alert_newest"] = monitor::newestId();
    d["demo"] = demo::enabled();
  });
}

// Forwards any new log lines to connected phones as "log" events.
void forwardLog() {
  // Collect first, send after: sending must not happen while the log is
  // locked, in case sending itself wants to log.
  struct Pending {
    uint32_t ms;
    dplog::Level level;
    char tag[sizeof(dplog::Line::tag)];
    char text[sizeof(dplog::Line::text)];
  };
  static Pending pending[8];
  size_t n = 0;
  const uint32_t from = lastLogSeqSent;
  dplog::forEachSince(from, [&](const dplog::Line& line) {
    if (n >= 8) return;
    pending[n].ms = line.ms;
    pending[n].level = line.level;
    memcpy(pending[n].tag, line.tag, sizeof(line.tag));
    memcpy(pending[n].text, line.text, sizeof(line.text));
    lastLogSeqSent = line.seq;
    ++n;
  });
  for (size_t i = 0; i < n; ++i) {
    bus::emit("log", [&](JsonObject d) {
      d["t"] = pending[i].ms;
      d["lvl"] = dplog::levelName(pending[i].level);
      d["tag"] = pending[i].tag;
      d["msg"] = pending[i].text;
    });
  }
}

}  // namespace

void setup() {
  Serial.begin(DP_SERIAL_BAUD);
  // Give the USB-serial chip a moment so the banner isn't lost on boot.
  delay(200);

  statusLed.begin();
  statusLed.setPattern(StatusLed::Pattern::Busy);  // busy while booting

  sysinfo::printBanner(Serial);
  dplog::begin();
  config::begin();
  screen::begin();            // CYD: splash while booting (does nothing headless)
  bus::begin();
  system_commands::begin(statusLed);

  storage::begin();
  storage_commands::begin();  // storage.info, time.set
  oui::begin();
  wifi_ap::begin();
  radio::begin();             // after the hotspot is up: reads its channel
  web_server::begin();
  serial_console::begin();
  wifi_scanner::begin(statusLed);
  sniffer::begin();
  packet_monitor::begin(statusLed);
  devices::begin();
  hunt::begin();
  names::begin();
  trusted::begin();
  normal::begin();            // "This is normal" list (what changed)
  ble::begin();
  demo::begin();              // after names + trusted: may swap their lists
  lan_watch::begin();
  checkup::begin();           // Network Check-up switch + permissions (sends nothing)
  station::begin();           // may rejoin the saved network (moves the hotspot's channel)
  history::begin();           // after the tables it saves
  monitor::begin(statusLed);  // last: may start listening at power-up (waits if on a network)

  if (statusLed.pattern() == StatusLed::Pattern::Busy) statusLed.setPattern(StatusLed::Pattern::Heartbeat);
  watchdog::begin();          // last: setup() itself may be slow (core/watchdog.h)
  LOGI("boot", "ready");
}

void loop() {
  statusLed.update();
  bus::process();
  web_server::update();
  serial_console::update();
  system_commands::update();
  wifi_scanner::update();
  demo::update();
  sniffer::update();
  packet_monitor::update();
  radio::update();
  hunt::update();
  monitor::update();
  ble::update();
  history::update();
  station::update();
  checkup::update();           // device sweep step (only while one runs)
  sysinfo::update();
  screen::update();

  const uint32_t now = millis();
  if (now - lastTelemetryMs >= kTelemetryMs) {
    lastTelemetryMs = now;
    sendTelemetry();
  }
  forwardLog();

  // Yield briefly so the WiFi/system tasks get CPU time.
  delay(1);
}
