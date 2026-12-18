// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/demo.h"

#include <esp_random.h>

#include <math.h>

#include "core/bus.h"
#include "core/config.h"
#include "core/log.h"
#include "core/names.h"
#include "core/net/station.h"
#include "core/recon/ble_scanner.h"
#include "core/recon/devices.h"
#include "core/recon/hunt.h"
#include "core/recon/monitor.h"
#include "core/recon/packet_monitor.h"
#include "core/recon/sniffer.h"
#include "core/recon/wifi_scanner.h"
#include "core/recon/normal.h"
#include "core/trusted.h"

namespace demo {
namespace {

// ---------------------------------------------------------------------------
// The made-up neighbourhood. Names and makers are invented; addresses are
// drawn at random (locally administered) each time demo mode starts.
// ---------------------------------------------------------------------------
const char* const kVendors[] = {
    nullptr,  // 0 = none: shows as a private / randomized address
    "Neon Networks", "Arcadia Wireless", "Gridline Systems", "Vapor Labs",
    "Cassette Electronics",
};

// Scripted scenes. A scene AP is only on the air while its scene runs.
enum Scene : uint8_t { kNone, kTwin, kRogue, kKarma };

using devices::kSecWep;
using devices::kSecWpa;
using devices::kSecWpa2;
using devices::kSecWpa3;
using devices::kSecEnterprise;

struct WorldAp {
  const char* ssid;
  const char* hiddenName;  // a hidden network's real name (revealed in a scene)
  uint8_t channel;
  int8_t base;             // typical signal, dBm
  uint8_t sec;
  uint8_t pmf;             // 0 off, 1 optional, 2 required
  bool wps, n, ax;
  uint8_t vendor;          // index into kVendors
  Scene scene;
};

const WorldAp kAps[] = {
    {"Lab-Net", nullptr, 6, -46, kSecWpa2 | kSecWpa3, 1, false, true, true, 1, kNone},
    {"Pixel Cafe", nullptr, 1, -63, kSecWpa2, 0, false, true, false, 2, kNone},
    {"Pixel Cafe Guest", nullptr, 1, -64, 0, 0, false, true, false, 2, kNone},
    {"Neon Arcade", nullptr, 11, -58, kSecWpa2, 0, true, true, false, 3, kNone},
    {"SynthShop-Staff", nullptr, 11, -73, kSecWpa2 | kSecEnterprise, 2, false, true, true, 3, kNone},
    {"", "Backstage", 6, -69, kSecWpa2, 0, false, true, false, 1, kNone},
    {"Grid Office", nullptr, 3, -79, kSecWpa3, 2, false, true, true, 4, kNone},
    {"VHS Rentals", nullptr, 9, -84, kSecWep, 0, false, false, false, 5, kNone},
    {"Sunset Diner", nullptr, 4, -76, kSecWpa | kSecWpa2, 0, true, true, false, 2, kNone},
    {"Cassette Lounge", nullptr, 8, -87, kSecWpa2, 0, false, true, false, 4, kNone},
    {"Library Public", nullptr, 13, -89, 0, 0, false, true, false, 3, kNone},
    // Scene radios (no maker: cheap attack gear usually has a random address).
    {"Neon Arcade", nullptr, 11, -55, 0, 0, false, true, false, 0, kTwin},
    {"Lab-Net", nullptr, 6, -61, kSecWpa2, 0, false, true, false, 0, kRogue},
    {"", nullptr, 6, -57, 0, 0, false, true, false, 0, kKarma},
};
constexpr size_t kApCount = sizeof(kAps) / sizeof(kAps[0]);
constexpr size_t kLabNet = 0, kCafe = 1, kHidden = 5, kTwinAp = 11, kRogueAp = 12, kKarmaAp = 13;

struct WorldClient {
  int8_t ap;          // index into kAps, -1 = not connected (only probes)
  int8_t base;
  uint8_t vendor;     // 0 = private address
  uint8_t activity;   // data frames per second on its channel, roughly
  const char* probes[2];
};

const WorldClient kClients[] = {
    {0, -52, 4, 12, {nullptr, nullptr}},
    {0, -60, 0, 6, {nullptr, nullptr}},
    {0, -48, 5, 20, {nullptr, nullptr}},
    {1, -66, 0, 8, {nullptr, nullptr}},
    {2, -70, 0, 5, {nullptr, nullptr}},
    {2, -72, 0, 3, {nullptr, nullptr}},
    {3, -61, 3, 10, {nullptr, nullptr}},
    {5, -71, 0, 4, {nullptr, nullptr}},
    {4, -75, 0, 4, {nullptr, nullptr}},
    {6, -80, 4, 3, {nullptr, nullptr}},
    {8, -78, 0, 3, {nullptr, nullptr}},
    {-1, -74, 0, 0, {"Airport_Free", "Hotel Lobby"}},
    {-1, -81, 0, 0, {"Grandmas WiFi", "Pixel Cafe"}},
    {-1, -86, 0, 0, {nullptr, nullptr}},  // asks "any network?" only
};
constexpr size_t kClientCount = sizeof(kClients) / sizeof(kClients[0]);
constexpr size_t kKarmaVictim = 11;

// Scene timeline, in seconds of listening, repeating every kLoopS.
constexpr uint32_t kLoopS = 360;
constexpr uint32_t kRevealAtS = 25;
constexpr uint32_t kTwinFromS = 40, kTwinToS = 130;
constexpr uint32_t kDeauthFromS = 75, kDeauthToS = 80;
constexpr uint32_t kRogueFromS = 150, kRogueToS = 240;
constexpr uint32_t kKarmaAtS = 265;  // three answers, 3 s apart

constexpr uint32_t kTickMs = 100;
// While sweeping, DeadPixel sits on any one channel only part of the time,
// so it hears only a share of each radio's frames.
constexpr float kSweepShare = 0.15f;

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
bool on = false;
bool scenes = true;
uint8_t apMac[kApCount][6];
uint8_t clientMac[kClientCount][6];
uint8_t phase[kApCount + kClientCount];  // per-radio signal wobble
char boardMacStr[18];
uint32_t clockMs = 0;     // listening time since demo mode started
uint32_t lastTickMs = 0;
uint32_t doneMask = 0;    // one-off scene steps done in this loop
uint32_t loopNo = 0;
uint16_t seq = 0;

sniffer::Frame frame;  // big: keep it off the stack

float rnd() { return (esp_random() & 0xFFFF) / 65536.0f; }

void randomMac(uint8_t out[6]) {
  esp_fill_random(out, 6);
  out[0] = (out[0] & 0xFC) | 0x02;  // unicast, locally administered
}


// Signal: typical level, a slow wobble (people walking about) and a little
// jitter, like a real reading.
int8_t rssiOf(size_t who, int8_t base) {
  const float period = 30000.0f + (who * 7000 % 40000);
  const float w = 4.0f * sinf(6.2832f * clockMs / period + phase[who] * 0.0246f);
  int v = base + static_cast<int>(lroundf(w + (rnd() * 4.0f - 2.0f)));
  return static_cast<int8_t>(constrain(v, -95, -30));
}

uint32_t loopS() { return (clockMs / 1000) % kLoopS; }
bool during(uint32_t from, uint32_t to) { return scenes && loopS() >= from && loopS() < to; }

bool apOnAir(size_t i) {
  switch (kAps[i].scene) {
    case kTwin: return during(kTwinFromS, kTwinToS);
    case kRogue: return during(kRogueFromS, kRogueToS);
    case kKarma: return false;  // never beacons; only answers probes
    default: return true;
  }
}

// How much of a channel DeadPixel hears right now (0 = not listening there).
float share(uint8_t ch) {
  const sniffer::Config& c = sniffer::config();
  if (c.sweep) return kSweepShare;
  return c.channel == ch ? 1.0f : 0.0f;
}

// A draw with average `mean` per tick (good enough as "Poisson").
uint32_t draws(float mean) {
  uint32_t n = static_cast<uint32_t>(mean);
  if (rnd() < mean - n) n++;
  return n;
}

// ---------------------------------------------------------------------------
// Frame builders. Each fills `frame` and hands it to the sniffer's tools.
// ---------------------------------------------------------------------------
uint8_t* header(uint8_t fc0, uint8_t fc1, const uint8_t* a1, const uint8_t* a2, const uint8_t* a3,
                uint8_t ch, int8_t rssi, sniffer::Kind kind) {
  memset(&frame, 0, offsetof(sniffer::Frame, data) + 64);
  frame.ms = millis();
  frame.rssi = rssi;
  frame.channel = ch;
  frame.kind = kind;
  frame.subtype = fc0 >> 4;
  uint8_t* p = frame.data;
  p[0] = fc0;
  p[1] = fc1;
  memcpy(p + 4, a1, 6);
  memcpy(p + 10, a2, 6);
  memcpy(p + 16, a3, 6);
  seq += 16;
  p[22] = seq & 0xFF;
  p[23] = seq >> 8;
  return p + 24;
}

void send(const uint8_t* end, uint16_t onAir = 0) {
  frame.captured = end - frame.data;
  frame.length = onAir ? onAir : frame.captured;
  sniffer::inject(frame);
}

uint8_t* ie(uint8_t* p, uint8_t id, const void* data, uint8_t len) {
  p[0] = id;
  p[1] = len;
  if (len) memcpy(p + 2, data, len);
  return p + 2 + len;
}

uint8_t* ssidIe(uint8_t* p, const char* name) {
  return ie(p, 0, name, name ? strlen(name) : 0);
}

// Beacon / probe response body: timestamp, interval, capability, elements.
uint8_t* apBody(uint8_t* p, const WorldAp& a, const char* name) {
  const uint64_t ts = static_cast<uint64_t>(millis()) * 1000;
  memcpy(p, &ts, 8);
  p[8] = 100;  // beacon interval: 100 TU (~102 ms)
  p[9] = 0;
  uint16_t cap = 0x0001;  // ESS
  if (a.sec) cap |= 0x0010;  // privacy
  if (a.n) cap |= 0x0400;
  p[10] = cap & 0xFF;
  p[11] = cap >> 8;
  p += 12;
  p = ssidIe(p, name);
  static const uint8_t rates[] = {0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24};
  p = ie(p, 1, rates, sizeof(rates));
  p = ie(p, 3, &a.channel, 1);
  if (a.n) {
    uint8_t ht[26] = {0x2c, 0x01};
    p = ie(p, 45, ht, sizeof(ht));
  }
  if (a.sec & (kSecWpa2 | kSecWpa3 | kSecEnterprise)) {
    // RSN: version 1, CCMP group + pairwise, then key-management suites.
    uint8_t r[26] = {1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4};
    uint8_t n = 12;
    uint8_t akms = 0;
    uint8_t list[8];
    if (a.sec & kSecEnterprise) list[akms++] = 1;
    else if (a.sec & kSecWpa2) list[akms++] = 2;
    if (a.sec & kSecWpa3) list[akms++] = 8;
    r[n++] = akms;
    r[n++] = 0;
    for (uint8_t i = 0; i < akms; ++i) {
      r[n++] = 0x00; r[n++] = 0x0f; r[n++] = 0xac; r[n++] = list[i];
    }
    const uint16_t caps = a.pmf == 2 ? 0x00C0 : a.pmf == 1 ? 0x0080 : 0;
    r[n++] = caps & 0xFF;
    r[n++] = caps >> 8;
    p = ie(p, 48, r, n);
  }
  static const uint8_t ext[] = {0x30, 0x48, 0x60, 0x6c};  // up to 54 Mb/s
  p = ie(p, 50, ext, sizeof(ext));
  if (a.sec & kSecWpa) {
    static const uint8_t wpa[] = {0x00, 0x50, 0xf2, 1, 1, 0, 0x00, 0x50, 0xf2, 2,
                                  1, 0, 0x00, 0x50, 0xf2, 2, 1, 0, 0x00, 0x50, 0xf2, 2};
    p = ie(p, 221, wpa, sizeof(wpa));
  }
  if (a.wps) {
    static const uint8_t wps[] = {0x00, 0x50, 0xf2, 4, 0x10, 0x4a, 0x00, 0x01, 0x10};
    p = ie(p, 221, wps, sizeof(wps));
  }
  if (a.ax) {
    static const uint8_t he[] = {35, 0, 0, 0, 0, 0, 0};
    p = ie(p, 255, he, sizeof(he));
  }
  return p;
}

const uint8_t kBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

void beacon(size_t i) {
  const WorldAp& a = kAps[i];
  uint8_t* p = header(0x80, 0, kBroadcast, apMac[i], apMac[i], a.channel,
                      rssiOf(i, a.base), sniffer::Kind::Mgmt);
  send(apBody(p, a, a.ssid));
}

void probeResponse(size_t i, size_t client, const char* name) {
  const WorldAp& a = kAps[i];
  uint8_t* p = header(0x50, 0, clientMac[client], apMac[i], apMac[i], a.channel,
                      rssiOf(i, a.base), sniffer::Kind::Mgmt);
  send(apBody(p, a, name));
}

void probeRequest(size_t c, const char* name, uint8_t ch) {
  uint8_t* p = header(0x40, 0, kBroadcast, clientMac[c], kBroadcast, ch,
                      rssiOf(kApCount + c, kClients[c].base), sniffer::Kind::Mgmt);
  p = ssidIe(p, name);
  static const uint8_t rates[] = {0x02, 0x04, 0x0b, 0x16, 0x0c, 0x12, 0x18, 0x24};
  send(ie(p, 1, rates, sizeof(rates)));
}

void dataFrame(size_t c) {
  const size_t ap = kClients[c].ap;
  const bool up = rnd() < 0.5f;  // client -> AP, or AP -> client
  const uint8_t ch = kAps[ap].channel;
  uint8_t* p;
  if (up) {
    p = header(0x88, 0x01 | 0x40, apMac[ap], clientMac[c], apMac[ap], ch,
               rssiOf(kApCount + c, kClients[c].base), sniffer::Kind::Data);
  } else {
    p = header(0x88, 0x02 | 0x40, clientMac[c], apMac[ap], apMac[ap], ch,
               rssiOf(ap, kAps[ap].base), sniffer::Kind::Data);
  }
  send(p + 2, 80 + (esp_random() % 1400));  // QoS data, protected
  // The ACK that follows. Control frames carry only a receiver address.
  memset(&frame, 0, offsetof(sniffer::Frame, data) + 16);
  frame.ms = millis();
  frame.rssi = up ? rssiOf(ap, kAps[ap].base) : rssiOf(kApCount + c, kClients[c].base);
  frame.channel = ch;
  frame.kind = sniffer::Kind::Ctrl;
  frame.subtype = 13;
  frame.data[0] = 0xD4;
  memcpy(frame.data + 4, up ? clientMac[c] : apMac[ap], 6);
  frame.captured = frame.length = 10;
  sniffer::inject(frame);
}

void deauth(size_t i) {
  const WorldAp& a = kAps[i];
  uint8_t* p = header(0xC0, 0, kBroadcast, apMac[i], apMac[i], a.channel, rssiOf(i, a.base) + 8,
                      sniffer::Kind::Mgmt);
  p[0] = 7;  // reason: class 3 frame from a non-associated station
  p[1] = 0;
  send(p + 2);
}

// Runs a one-off scene step once per loop.
bool once(uint8_t bit, uint32_t atS) {
  if (!scenes || loopS() < atS || (doneMask & (1u << bit))) return false;
  doneMask |= 1u << bit;
  return true;
}

void tick() {
  const uint32_t loop = clockMs / 1000 / kLoopS;
  if (loop != loopNo) {
    loopNo = loop;
    doneMask = 0;
  }

  // Access points beacon about ten times a second.
  for (size_t i = 0; i < kApCount; ++i) {
    if (!apOnAir(i)) continue;
    for (uint32_t n = draws(1.0f * share(kAps[i].channel)); n; --n) beacon(i);
  }

  // Connected devices chat with their access point.
  for (size_t c = 0; c < kClientCount; ++c) {
    const WorldClient& w = kClients[c];
    if (w.ap < 0) continue;
    const float mean = w.activity * share(kAps[w.ap].channel) * kTickMs / 1000.0f;
    for (uint32_t n = draws(mean); n; --n) dataFrame(c);
  }

  // Unconnected phones ask around for networks they know, on every channel.
  for (size_t c = 0; c < kClientCount; ++c) {
    const WorldClient& w = kClients[c];
    if (w.ap >= 0) continue;
    const uint8_t ch = 1 + esp_random() % sniffer::kChannels;
    if (share(ch) == 0 || rnd() >= 0.05f) continue;
    const uint8_t pick = esp_random() % 3;
    probeRequest(c, pick < 2 ? w.probes[pick] : nullptr, ch);
  }

  // Scene: a hidden network answers a probe, which gives its name away.
  if (once(0, kRevealAtS) && share(kAps[kHidden].channel) > 0) {
    probeResponse(kHidden, 7, kAps[kHidden].hiddenName);
  }

  // Scene: someone floods "Pixel Cafe" with forged deauthentication frames.
  if (during(kDeauthFromS, kDeauthToS) && share(kAps[kCafe].channel) > 0) {
    deauth(kCafe);
    deauth(kCafe);
  }

  // Scene: a karma box answers a phone's probes under every name it asks for.
  static const char* const kKarmaNames[] = {"Airport_Free", "Hotel Lobby", "Pixel Cafe Guest"};
  for (uint8_t k = 0; k < 3; ++k) {
    if (!once(1 + k, kKarmaAtS + 3 * k)) continue;
    if (share(kAps[kKarmaAp].channel) == 0) continue;
    probeRequest(kKarmaVictim, kKarmaNames[k], kAps[kKarmaAp].channel);
    probeResponse(kKarmaAp, kKarmaVictim, kKarmaNames[k]);
  }
}

// ---------------------------------------------------------------------------
// Switching
// ---------------------------------------------------------------------------
void buildWorld() {
  for (auto& m : apMac) randomMac(m);
  for (auto& m : clientMac) randomMac(m);
  esp_fill_random(phase, sizeof(phase));
  uint8_t board[6];
  randomMac(board);
  snprintf(boardMacStr, sizeof(boardMacStr), "%02X:%02X:%02X:%02X:%02X:%02X", board[0], board[1],
           board[2], board[3], board[4], board[5]);
  clockMs = 0;
  loopNo = 0;
  doneMask = 0;

  // The demo's own nicknames and trusted network, in RAM only.
  names::demoAdd(apMac[kLabNet], "Lab router");
  names::demoAdd(clientMac[0], "Teacher's laptop");
  names::demoAdd(clientMac[2], "Projector");
  trusted::demoAdd(apMac[kLabNet], kAps[kLabNet].ssid);
}

void fillState(JsonObject o) {
  o["on"] = on;
  o["scenes"] = scenes;
  o["clock_s"] = clockMs / 1000;
}

void apply(bool want) {
  // Drop everything heard so far: real data must not show in demo mode, and
  // made-up data must not linger once it ends.
  if (hunt::active() || sniffer::running()) sniffer::stop();  // Hunt ends itself
  devices::clear();
  monitor::clearAll();
  wifi_scanner::clearResults();
  // Demo mode never touches real networks: leave a joined one (it stays
  // saved; Join again after demo mode).
  if (want) station::leave("demo mode");
  on = want;
  ble::demoSwitched();  // after `on` changes: the BLE state it sends says which
  names::useDemo(on);
  trusted::useDemo(on);
  normal::useDemo(on);
  if (on) buildWorld();
  dplog::startFresh();
  LOGI("demo", "demo mode %s", on ? "ON: made-up networks, nothing real is shown" : "off");
  packet_monitor::announceState();
  bus::emit("demo.state", fillState);
}

const char* setCmd(JsonVariantConst params, JsonObject out) {
  if (params["scenes"].is<bool>()) scenes = params["scenes"].as<bool>();
  if (params["on"].is<bool>()) {
    const bool want = params["on"].as<bool>();
    if (want != on) {
      if (wifi_scanner::running()) return "a WiFi scan is running; try again in a moment";
      config::setDemo(want);
      apply(want);
    } else {
      bus::emit("demo.state", fillState);
    }
  }
  fillState(out);
  return nullptr;
}

#ifdef DP_STRESS
// ---------------------------------------------------------------------------
// Test hook, compiled out of normal builds (-DDP_STRESS=1 only). Fills the
// device tables with worst-case made-up entries (long names, four probed
// names per client) so memory can be measured with every table full. Demo
// mode and the sniffer must be on; nothing is transmitted.
// ---------------------------------------------------------------------------
const char* stressCmd(JsonVariantConst params, JsonObject out) {
  if (!on || !sniffer::running()) return "turn demo mode and the sniffer on first";
  const uint16_t nAps = params["aps"] | 64;
  const uint16_t nClients = params["clients"] | 128;
  char name[33];
  uint8_t ap[6], cl[6];
  for (uint16_t i = 0; i < nAps; ++i) {
    randomMac(ap);
    snprintf(name, sizeof(name), "StressNet-%04u-ABCDEFGHIJKLMNOP", i);
    const WorldAp& a = kAps[i % kApCount];
    uint8_t* p = header(0x80, 0, kBroadcast, ap, ap, a.channel, -60, sniffer::Kind::Mgmt);
    send(apBody(p, a, name));
  }
  for (uint16_t i = 0; i < nClients; ++i) {
    randomMac(cl);
    for (int k = 0; k < 4; ++k) {
      snprintf(name, sizeof(name), "Probed-%04u-%d-ABCDEFGHIJKLMNOPQ", i, k);
      uint8_t* p = header(0x40, 0, kBroadcast, cl, kBroadcast, 6, -70, sniffer::Kind::Mgmt);
      send(ssidIe(p, name));
    }
  }
  out["aps"] = nAps;
  out["clients"] = nClients;
  return nullptr;
}
#endif

}  // namespace

void begin() {
  bus::registerCommand("demo.set", "Demo mode: made-up networks for videos {on, scenes?}", setCmd);
#ifdef DP_STRESS
  bus::registerCommand("demo.stress", "TEST BUILD ONLY: fill device tables {aps, clients}", stressCmd);
#endif
  bus::registerCommand("demo.status", "Demo mode state",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         fillState(out);
                         return nullptr;
                       });
  if (config::demo()) {
    on = true;
    names::useDemo(true);
    trusted::useDemo(true);
    normal::useDemo(true);
    buildWorld();
    LOGI("demo", "demo mode is on (saved setting)");
  }
}

void update() {
  if (!on) return;
  const uint32_t now = millis();
  if (now - lastTickMs < kTickMs) return;
  const uint32_t dt = now - lastTickMs;
  lastTickMs = now;
  if (!sniffer::running()) return;
  clockMs += dt > 1000 ? kTickMs : dt;
  tick();
}

bool enabled() { return on; }

bool vendorOf(const uint8_t mac[6], char* out, size_t len) {
  if (!on) return false;
  for (size_t i = 0; i < kApCount; ++i) {
    if (memcmp(apMac[i], mac, 6) == 0) {
      if (!kVendors[kAps[i].vendor]) return false;
      strlcpy(out, kVendors[kAps[i].vendor], len);
      return true;
    }
  }
  for (size_t c = 0; c < kClientCount; ++c) {
    if (memcmp(clientMac[c], mac, 6) == 0) {
      if (!kVendors[kClients[c].vendor]) return false;
      strlcpy(out, kVendors[kClients[c].vendor], len);
      return true;
    }
  }
  return false;
}

const char* boardMac() { return boardMacStr; }

void forEachScanAp(const std::function<void(const ScanAp&)>& fn) {
  if (!on) return;
  for (size_t i = 0; i < kApCount; ++i) {
    if (!apOnAir(i)) continue;
    const WorldAp& a = kAps[i];
    ScanAp s;
    memcpy(s.bssid, apMac[i], 6);
    s.ssid = a.ssid;
    s.channel = a.channel;
    s.rssi = rssiOf(i, a.base);
    s.sec = a.sec;
    s.n = a.n;
    s.vendor = kVendors[a.vendor];
    fn(s);
  }
}

}  // namespace demo
