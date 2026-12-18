// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/hunt.h"

#include <Arduino.h>

#include "core/bus.h"
#include "core/log.h"
#include "core/recon/devices.h"
#include "core/recon/packet_monitor.h"
#include "core/radio.h"
#include "core/recon/sniffer.h"
#include "core/recon/wifi_scanner.h"

namespace hunt {
namespace {

constexpr uint32_t kTickMs = 250;
// Longest possible listen per pass; the 150 ms trips home are unavoidable
// while the phone is connected (see sniffer.h).
constexpr uint16_t kDwellMs = 400;

bool hunting = false;
bool isAp = false;
uint8_t target[6];
uint8_t channel = 0;

// What to restore afterwards.
bool hadSniffer = false;
sniffer::Config before;

// This window (written by the frame consumer, read by update(); both run in
// loop(), so no locking needed).
int8_t windowBest = -127;
uint16_t windowFrames = 0;
int8_t bestEver = -127;
uint32_t lastHeardMs = 0;
uint32_t lastTickMs = 0;

void macStr(const uint8_t* m, char out[18]) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

bool parseMac(const char* s, uint8_t out[6]) {
  unsigned v[6];
  if (!s || sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
    return false;
  }
  for (int i = 0; i < 6; ++i) out[i] = static_cast<uint8_t>(v[i]);
  return true;
}

void fillState(JsonObject o) {
  o["active"] = hunting;
  if (!hunting) return;
  char m[18];
  macStr(target, m);
  o["mac"] = m;
  o["ch"] = channel;
  o["ap"] = isAp;
}

// Only frames the target itself sent: its address is the transmitter
// (addr2). Control frames like ACK carry no transmitter, so they're skipped.
void onFrame(const sniffer::Frame& f) {
  if (!hunting || f.own || f.kind == sniffer::Kind::Ctrl || f.captured < 16) return;
  if (memcmp(f.data + 10, target, 6) != 0) return;
  windowFrames++;
  if (f.rssi > windowBest) windowBest = f.rssi;
  if (f.rssi > bestEver) bestEver = f.rssi;
  lastHeardMs = f.ms;
}

void restoreSniffer() {
  sniffer::stop();
  if (hadSniffer) sniffer::start(before);
  packet_monitor::announceState();
}

void end(const char* why) {
  if (!hunting) return;
  hunting = false;
  LOGI("hunt", "hunt ended (%s)", why);
  bus::emit("hunt.state", fillState);
}

const char* startCmd(JsonVariantConst params, JsonObject out) {
  uint8_t mac[6];
  if (!parseMac(params["mac"] | "", mac)) return "mac must look like aa:bb:cc:dd:ee:ff";
  if (const char* why = radio::request(radio::User::Hunt)) return why;
  bool ap = false;
  const uint8_t ch = devices::channelOf(mac, ap);
  if (ch < 1 || ch > sniffer::kChannels) {
    return "haven't heard that device's channel yet; listen on the Devices tab first";
  }
  const char* paused = radio::makeRoom(radio::User::Hunt);

  if (hunting) {
    // Switching targets: keep the original "before" state.
    sniffer::stop();
  } else {
    hadSniffer = sniffer::running();
    before = sniffer::config();
    sniffer::stop();
  }

  sniffer::Config c;
  c.sweep = false;
  c.channel = ch;
  c.dwellMs = kDwellMs;
  if (const char* err = sniffer::start(c)) {
    hunting = false;
    if (hadSniffer) sniffer::start(before);
    packet_monitor::announceState();
    return err;
  }

  memcpy(target, mac, 6);
  isAp = ap;
  channel = ch;
  hunting = true;
  windowBest = bestEver = -127;
  windowFrames = 0;
  lastHeardMs = 0;
  lastTickMs = millis();

  char m[18];
  macStr(mac, m);
  LOGI("hunt", "hunting %s on channel %u", m, ch);
  packet_monitor::announceState();
  bus::emit("hunt.state", fillState);
  fillState(out);
  if (paused) out["paused"] = paused;
  return nullptr;
}

}  // namespace

void begin() {
  sniffer::addConsumer(onFrame);
  bus::registerCommand("hunt.start", "Hunt mode: live signal of one device {mac}", startCmd);
  bus::registerCommand("hunt.stop", "Leave Hunt mode",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         if (hunting) {
                           end("stopped");
                           restoreSniffer();
                         }
                         fillState(out);
                         return nullptr;
                       });
  bus::registerCommand("hunt.status", "Hunt mode state",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         fillState(out);
                         return nullptr;
                       });
}

void update() {
  if (!hunting) return;
  // Someone stopped or re-started the sniffer from the Monitor tab.
  const sniffer::Config& c = sniffer::config();
  if (!sniffer::running() || c.sweep || c.channel != channel) {
    end("sniffer changed");
    return;
  }
  const uint32_t now = millis();
  if (now - lastTickMs < kTickMs) return;
  lastTickMs = now;
  bus::emit("hunt.rssi", [&](JsonObject d) {
    if (windowFrames) d["rssi"] = windowBest;
    if (bestEver > -127) d["best"] = bestEver;
    d["frames"] = windowFrames;
    d["ch"] = channel;
    if (lastHeardMs) d["quiet_ms"] = now - lastHeardMs;
  });
  windowBest = -127;
  windowFrames = 0;
}

bool active() { return hunting; }

bool targetMac(uint8_t out[6]) {
  if (!hunting) return false;
  memcpy(out, target, 6);
  return true;
}

}  // namespace hunt
