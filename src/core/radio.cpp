// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/radio.h"

#include <WiFi.h>
#include <esp_wifi.h>

#include <vector>

#include "core/bus.h"
#include "core/log.h"
#include "hal/board.h"
#include "core/net/station.h"
#include "core/recon/ble_scanner.h"
#include "core/recon/demo.h"
#include "core/recon/hunt.h"
#include "core/recon/monitor.h"
#include "core/recon/packet_monitor.h"
#include "core/recon/sniffer.h"
#include "core/recon/wifi_scanner.h"

namespace radio {
namespace {

constexpr uint32_t kHomeCheckMs = 1000;
// While the board is on a network, the other heavy modes are refused with
// this (one radio mode at a time). Refused rather than paused: leaving the
// network by surprise would cut off whatever the user is doing on it.
constexpr const char* kOnNetwork =
    "DeadPixel is on a network (Network tab); leave it first. One radio mode at a time on this board";

uint8_t home = 0;  // 0 = not read yet
uint32_t lastHomeCheckMs = 0;
std::vector<std::function<void(uint8_t, uint8_t)>> listeners;
// millis() until which the radio stays home (see holdHome). Written from the
// web server's task, read from loop(): one aligned 32-bit word, so no lock.
volatile uint32_t holdUntilMs = 0;

uint32_t holdLeftMs() {
  const int32_t left = static_cast<int32_t>(holdUntilMs - millis());
  return left > 0 ? static_cast<uint32_t>(left) : 0;
}

uint8_t readHome() {
  // On a network (Stage 7) the hotspot runs on the station's channel: the
  // radio has one channel, and the AP settings still show the old one.
  if (station::joined()) {
    const int32_t ch = WiFi.channel();
    if (ch >= 1 && ch <= sniffer::kChannels) return static_cast<uint8_t>(ch);
  }
  wifi_config_t conf;
  if (esp_wifi_get_config(WIFI_IF_AP, &conf) == ESP_OK && conf.ap.channel >= 1 &&
      conf.ap.channel <= sniffer::kChannels) {
    return conf.ap.channel;
  }
  return 1;
}

// Monitor mode lends its sweep to a WiFi scan and takes it back after.
bool lendable() { return monitor::armed() && holder() == User::Listen; }

void fillStatus(JsonObject o) {
  o["holder"] = userName(holder());
  o["home"] = homeChannel();
  o["lendable"] = lendable();
  o["home_hold_ms"] = holdLeftMs();
  o["one_at_a_time"] = oneAtATime();
  o["bluetooth"] = ble::running();
  o["station"] = station::active();
}

}  // namespace

const char* userName(User u) {
  switch (u) {
    case User::None: return "none";
    case User::Listen: return "listen";
    case User::Hunt: return "hunt";
    case User::Scan: return "scan";
    case User::Station: return "station";
    case User::Bluetooth: return "bluetooth";
  }
  return "none";
}

User holder() {
  if (wifi_scanner::running()) return User::Scan;
  if (hunt::active()) return User::Hunt;
  if (sniffer::running()) return User::Listen;
  if (station::active()) return User::Station;
  if (ble::running()) return User::Bluetooth;
  return User::None;
}

// The rules. The same answers the tools used to give one by one, plus one
// fix: a WiFi scan no longer cuts Hunt mode off when monitor mode is on.
const char* request(User who) {
  const User now = holder();
  if (now == who) return nullptr;
  switch (who) {
    case User::Scan:
      if (now == User::Hunt) return "Hunt mode is using the radio; leave Hunt first";
      // The radio can't scan while it is still finding and joining a network.
      if (station::active() && !station::joined()) return "joining a network; try again in a moment";
      if (now == User::Listen && !lendable()) return "stop the packet monitor first";
      return nullptr;
    case User::Hunt:
    case User::Listen:
      if (now == User::Scan) return "a WiFi scan is running; try again in a moment";
      if (who == User::Listen && now == User::Hunt) return "Hunt mode is using the radio; leave Hunt first";
      if (oneAtATime() && station::active()) return kOnNetwork;
      return nullptr;
    case User::Station:
      // Joining is deliberate and the phone warned first: it stops plain
      // listening and Bluetooth (makeRoom), but not a scan or Hunt.
      if (now == User::Scan) return "a WiFi scan is running; try again in a moment";
      if (now == User::Hunt) return "Hunt mode is using the radio; leave Hunt first";
      return nullptr;
    case User::Bluetooth:
      if (oneAtATime() && station::active()) return kOnNetwork;
      // Hunt is a deliberate, short search; don't cut it off. Plain
      // listening gives way (makeRoom), and a WiFi scan just pauses the
      // Bluetooth scan until it's done.
      if (oneAtATime() && now == User::Hunt) {
        return "Hunt mode is using the radio; leave Hunt first (one radio mode at a time on this board)";
      }
      return nullptr;
    case User::None:
      return nullptr;
  }
  return nullptr;
}

// Demo mode uses no radio at all (made-up frames and adverts, NimBLE never
// loads), so WiFi and Bluetooth views can run together there.
bool oneAtATime() { return !board::kRadioTogether && !demo::enabled(); }

bool bluetoothHolds() { return oneAtATime() && ble::running(); }

const char* waitingFor() {
  if (!oneAtATime()) return nullptr;
  if (station::active()) return "network";
  if (ble::running()) return "bluetooth";
  return nullptr;
}

const char* makeRoom(User who) {
  if (!oneAtATime()) return nullptr;
  switch (who) {
    case User::Station:
      // Joining stops WiFi listening or Bluetooth, whichever runs (on a
      // one-at-a-time board only one of them can).
      if (sniffer::running() && !hunt::active()) {
        LOGI("radio", "one radio mode at a time: WiFi listening paused to join a network");
        packet_monitor::yieldRadio();
        return "wifi";
      }
      if (!ble::running()) return nullptr;
      LOGI("radio", "one radio mode at a time: Bluetooth scan stopped to join a network");
      ble::stop();
      return "bluetooth";
    case User::Listen:
    case User::Hunt:
      if (!ble::running()) return nullptr;
      LOGI("radio", "one radio mode at a time: Bluetooth scan stopped for %s", userName(who));
      ble::stop();
      return "bluetooth";
    case User::Bluetooth:
      if (!sniffer::running() || hunt::active()) return nullptr;
      LOGI("radio", "one radio mode at a time: WiFi listening paused for Bluetooth");
      packet_monitor::yieldRadio();
      return "wifi";
    case User::Scan:
    case User::None:
      return nullptr;
  }
  return nullptr;
}

uint8_t homeChannel() {
  if (!home) home = readHome();
  return home;
}

void holdHome(uint32_t ms) {
  const uint32_t until = millis() + ms;
  if (static_cast<int32_t>(until - holdUntilMs) > 0) holdUntilMs = until;
}

bool homeHeld() { return holdLeftMs() > 0; }

void onHomeChange(std::function<void(uint8_t, uint8_t)> fn) { listeners.push_back(std::move(fn)); }

void begin() {
  home = readHome();
  bus::registerCommand("radio.status", "Who is using the WiFi radio, and the hotspot's channel",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         fillStatus(out);
                         return nullptr;
                       });
}

void update() {
  const uint32_t now = millis();
  if (now - lastHomeCheckMs < kHomeCheckMs) return;
  lastHomeCheckMs = now;
  const uint8_t ch = readHome();
  if (ch == home) return;
  const uint8_t from = home;
  home = ch;
  LOGW("radio", "hotspot moved from channel %u to %u", from, ch);
  for (const auto& fn : listeners) fn(from, ch);
  bus::emit("radio.state", fillStatus);
}

}  // namespace radio
