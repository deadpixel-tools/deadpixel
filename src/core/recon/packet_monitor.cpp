// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/packet_monitor.h"

#include "core/bus.h"
#include "core/log.h"
#include "core/radio.h"
#include "core/recon/monitor.h"
#include "core/recon/sniffer.h"
#include "core/recon/wifi_scanner.h"

namespace packet_monitor {
namespace {

constexpr uint32_t kIntervalMs = 1000;

StatusLed* statusLed = nullptr;
StatusLed::Pattern ledBefore = StatusLed::Pattern::Heartbeat;

sniffer::Counters prev{};
uint32_t lastStatsMs = 0;
uint32_t startedMs = 0;

// "Devices heard this second": distinct transmitter addresses (addr2), kept
// in a tiny open-addressing set that is cleared every interval. This is the
// part of the monitor that consumes queued frames, which proves the frame
// pipeline that Stage 4's tools will use.
constexpr size_t kSetSize = 128;  // power of two
uint8_t seen[kSetSize][6];
bool seenUsed[kSetSize];
uint16_t seenCount = 0;
uint16_t seenOverflow = 0;

void clearSeen() {
  memset(seenUsed, 0, sizeof(seenUsed));
  seenCount = 0;
  seenOverflow = 0;
}

void noteTransmitter(const uint8_t* mac) {
  uint32_t h = 2166136261u;  // FNV-1a hash of the 6 bytes
  for (int i = 0; i < 6; ++i) h = (h ^ mac[i]) * 16777619u;
  for (size_t probe = 0; probe < kSetSize; ++probe) {
    const size_t slot = (h + probe) & (kSetSize - 1);
    if (!seenUsed[slot]) {
      seenUsed[slot] = true;
      memcpy(seen[slot], mac, 6);
      seenCount++;
      return;
    }
    if (memcmp(seen[slot], mac, 6) == 0) return;
  }
  seenOverflow++;  // more than kSetSize devices this second
}

void onFrame(const sniffer::Frame& f) {
  if (f.own) return;
  // Control frames like ACK/CTS carry no transmitter address.
  if (f.kind == sniffer::Kind::Ctrl || f.captured < 16) return;
  noteTransmitter(f.data + 10);
}

void fillStatus(JsonObject out) {
  const sniffer::Config& c = sniffer::config();
  out["running"] = sniffer::running();
  out["mode"] = c.sweep ? "sweep" : "channel";
  out["channel"] = c.channel;
  out["dwell_ms"] = c.dwellMs;
  out["home_channel"] = sniffer::homeChannel();
  out["seconds"] = sniffer::running() ? (millis() - startedMs) / 1000 : 0;
}

void sendStats(uint32_t elapsedMs) {
  sniffer::Counters now;
  sniffer::snapshot(now);

  const float secs = elapsedMs / 1000.0f;
  auto rate = [&](uint32_t a, uint32_t b) {
    return static_cast<uint32_t>((a - b) / secs + 0.5f);
  };

  const uint32_t ownDelta = now.own - prev.own;
  const uint32_t totalDelta = now.total - prev.total;
  const uint32_t frames = totalDelta - ownDelta;

  bus::emit("sniff.stats", [&](JsonObject d) {
    fillStatus(d);
    d["pps"] = static_cast<uint32_t>(frames / secs + 0.5f);
    d["own_pps"] = static_cast<uint32_t>(ownDelta / secs + 0.5f);
    d["rssi_avg"] = totalDelta ? static_cast<int>((now.rssiSum - prev.rssiSum) /
                                                  static_cast<int32_t>(totalDelta))
                               : 0;
    d["devices"] = seenCount;
    d["devices_more"] = seenOverflow > 0;
    d["drops"] = now.queueDrops - prev.queueDrops;

    // Per-type rates. Own traffic is mostly data/ACKs between your phone and
    // the board, so it's subtracted from the totals above, not per type.
    JsonObject t = d["types"].to<JsonObject>();
    t["beacon"] = rate(now.mgmt[sniffer::kBeacon], prev.mgmt[sniffer::kBeacon]);
    t["probe_req"] = rate(now.mgmt[sniffer::kProbeReq], prev.mgmt[sniffer::kProbeReq]);
    t["probe_resp"] = rate(now.mgmt[sniffer::kProbeResp], prev.mgmt[sniffer::kProbeResp]);
    t["auth"] = rate(now.mgmt[sniffer::kAuth], prev.mgmt[sniffer::kAuth]);
    t["assoc"] = rate(now.mgmt[sniffer::kAssocReq] + now.mgmt[sniffer::kAssocResp] +
                          now.mgmt[sniffer::kReassocReq] + now.mgmt[sniffer::kReassocResp],
                      prev.mgmt[sniffer::kAssocReq] + prev.mgmt[sniffer::kAssocResp] +
                          prev.mgmt[sniffer::kReassocReq] + prev.mgmt[sniffer::kReassocResp]);
    t["deauth"] = rate(now.mgmt[sniffer::kDeauth], prev.mgmt[sniffer::kDeauth]);
    t["disassoc"] = rate(now.mgmt[sniffer::kDisassoc], prev.mgmt[sniffer::kDisassoc]);
    t["action"] = rate(now.mgmt[sniffer::kAction], prev.mgmt[sniffer::kAction]);
    t["data"] = rate(now.data, prev.data);
    t["ctrl"] = rate(now.ctrl, prev.ctrl);

    JsonArray ch = d["channels"].to<JsonArray>();
    for (int i = 1; i <= sniffer::kChannels; ++i) {
      ch.add(rate(now.perChannel[i], prev.perChannel[i]));
    }
  });

  prev = now;
  clearSeen();
}

const char* startCmd(JsonVariantConst params, JsonObject out) {
  if (const char* why = radio::request(radio::User::Listen)) return why;
  const char* paused = radio::makeRoom(radio::User::Listen);
  sniffer::Config c;
  const char* mode = params["mode"] | "sweep";
  c.sweep = strcmp(mode, "channel") != 0;
  c.channel = params["channel"] | sniffer::homeChannel();
  c.dwellMs = params["dwell_ms"] | 250;
  if (const char* err = sniffer::start(c)) return err;

  startedMs = millis();
  lastStatsMs = millis();
  sniffer::snapshot(prev);
  clearSeen();
  ledBefore = statusLed->pattern();
  statusLed->setPattern(StatusLed::Pattern::Busy);
  bus::emit("sniff.state", fillStatus);
  fillStatus(out);
  if (paused) out["paused"] = paused;
  return nullptr;
}

}  // namespace

void begin(StatusLed& led) {
  statusLed = &led;
  sniffer::addConsumer(onFrame);

  bus::registerCommand("sniff.start",
                       "Packet monitor {mode=sweep|channel, channel, dwell_ms=250}",
                       startCmd);
  bus::registerCommand("sniff.stop", "Stop the packet monitor",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         if (monitor::armed() && sniffer::running()) {
                           return "monitor mode is keeping the listener on; turn monitor mode off first";
                         }
                         if (sniffer::running()) {
                           sniffer::stop();
                           statusLed->setPattern(ledBefore);
                         }
                         bus::emit("sniff.state", fillStatus);
                         fillStatus(out);
                         return nullptr;
                       });
  bus::registerCommand("sniff.status", "Packet monitor state",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         fillStatus(out);
                         return nullptr;
                       });
}

void yieldRadio() {
  if (!sniffer::running()) return;
  sniffer::stop();
  if (statusLed->pattern() == StatusLed::Pattern::Busy) statusLed->setPattern(StatusLed::Pattern::Heartbeat);
  bus::emit("sniff.state", fillStatus);
}

void announceState() {
  if (sniffer::running() && !startedMs) startedMs = millis();
  bus::emit("sniff.state", fillStatus);
}

void update() {
  if (!sniffer::running()) return;
  const uint32_t now = millis();
  if (now - lastStatsMs >= kIntervalMs) {
    sendStats(now - lastStatsMs);
    lastStatsMs = now;
  }
}

}  // namespace packet_monitor
