// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/wifi_scanner.h"

#include <WiFi.h>
#include <esp_wifi.h>

#include <algorithm>
#include <vector>

#include "core/bus.h"
#include "core/log.h"
#include "core/net/checkup_rules.h"
#include "core/recon/demo.h"
#include "core/recon/devices.h"
#include "core/recon/oui.h"
#include "core/recon/monitor.h"
#include "core/recon/packet_monitor.h"
#include "core/radio.h"
#include "core/safe_text.h"
#include "core/recon/sniffer.h"
#include "hal/board.h"

namespace wifi_scanner {
namespace {

constexpr size_t kMaxResults = board::kMaxScanResults;  // strongest networks kept per scan
constexpr uint8_t kChannels = 13;      // 2.4 GHz channels 1-13
constexpr uint32_t kDefaultDwellMs = 150;   // > one beacon interval (102 ms)
constexpr uint32_t kMinDwellMs = 60;
constexpr uint32_t kMaxDwellMs = 500;
// wifi.scan.last sends this many networks per reply. 64 networks in one
// reply came to ~10 KB, which the bus refuses (too large for free memory)
// when Bluetooth is on in a busy place, and the Scan tab stayed empty.
constexpr size_t kPage = 16;

struct Ap {
  uint8_t bssid[6];
  char ssid[33];
  uint8_t channel;
  int8_t rssi;
  uint8_t auth;      // wifi_auth_mode_t
  bool b, g, n;      // 802.11 modes advertised
  char vendor[OUI_NAME_MAX];
  bool randomized;   // locally administered MAC (no real vendor)
};

struct Channel {
  uint8_t aps = 0;        // networks whose primary channel this is
  int8_t strongest = -127;
  float load = 0;         // overlap-weighted "how busy" score
};

StatusLed* statusLed = nullptr;
StatusLed::Pattern ledBefore = StatusLed::Pattern::Heartbeat;

bool scanning = false;
bool demoScan = false;   // demo mode: pretend to scan, then list the demo world
// Set by the WiFi event task when the driver reports the scan finished.
volatile bool scanDoneEvent = false;
uint32_t scanDeadlineMs = 0;
bool scanPassive = true;
uint32_t scanStartedMs = 0;
uint32_t lastTookMs = 0;
uint32_t lastScanAtMs = 0;

// Holds at most kMaxResults (the strongest), reserved once: a busy street
// can report 100+ networks, and growing the vector for all of them first
// cost ~9 KB that it then kept for good.
std::vector<Ap> results;
Channel channels[kChannels];
uint16_t scanId = 0;  // bumps with every finished scan: pages of one scan share it

const char* authName(uint8_t a) {
  switch (a) {
    case WIFI_AUTH_OPEN:            return "open";
    case WIFI_AUTH_WEP:             return "WEP";
    case WIFI_AUTH_WPA_PSK:         return "WPA";
    case WIFI_AUTH_WPA2_PSK:        return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Enterprise";
    case WIFI_AUTH_WPA3_PSK:        return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/WPA3";
    default:                        return "other";
  }
}

// How much does an AP on channel `ap` spill onto channel `ch`? 2.4 GHz
// channels are 5 MHz apart but a WiFi signal is ~20 MHz wide, so it bleeds
// into its neighbours: full weight on its own channel, fading out by +-4.
float overlap(int ap, int ch) {
  static const float kWeight[] = {1.0f, 0.7f, 0.4f, 0.15f};
  const int d = abs(ap - ch);
  return d < 4 ? kWeight[d] : 0.0f;
}

// Louder neighbours matter more: map -95..-35 dBm to 0..1.
float loudness(int rssi) {
  const float x = (rssi + 95) / 60.0f;
  return x < 0 ? 0 : (x > 1 ? 1 : x);
}

void clearAll() {
  results.clear();
  if (results.capacity() < kMaxResults) results.reserve(kMaxResults);
  for (Channel& c : channels) c = Channel{};
}

// Adds one network to the channel occupancy numbers (every network counts)
// and to the results (only the kMaxResults strongest are kept).
void addResult(const Ap& ap) {
  if (results.size() < kMaxResults) {
    results.push_back(ap);
  } else {
    auto weakest = std::min_element(results.begin(), results.end(),
                                    [](const Ap& a, const Ap& b) { return a.rssi < b.rssi; });
    if (ap.rssi > weakest->rssi) *weakest = ap;
  }
  if (ap.channel >= 1 && ap.channel <= kChannels) {
    Channel& own = channels[ap.channel - 1];
    own.aps++;
    if (ap.rssi > own.strongest) own.strongest = ap.rssi;
    for (int ch = 1; ch <= kChannels; ++ch) {
      channels[ch - 1].load += overlap(ap.channel, ch) * loudness(ap.rssi);
    }
  }
}

void sortResults() {
  std::sort(results.begin(), results.end(),
            [](const Ap& a, const Ap& b) { return a.rssi > b.rssi; });
}

// Demo mode: the made-up networks, translated into what a scan reports.
void collectDemo() {
  clearAll();
  demo::forEachScanAp([](const demo::ScanAp& s) {
    Ap ap{};
    memcpy(ap.bssid, s.bssid, 6);
    strlcpy(ap.ssid, s.ssid, sizeof(ap.ssid));
    ap.channel = s.channel;
    ap.rssi = s.rssi;
    using namespace devices;
    if (s.sec & kSecEnterprise) ap.auth = WIFI_AUTH_WPA2_ENTERPRISE;
    else if ((s.sec & kSecWpa2) && (s.sec & kSecWpa3)) ap.auth = WIFI_AUTH_WPA2_WPA3_PSK;
    else if (s.sec & kSecWpa3) ap.auth = WIFI_AUTH_WPA3_PSK;
    else if ((s.sec & kSecWpa) && (s.sec & kSecWpa2)) ap.auth = WIFI_AUTH_WPA_WPA2_PSK;
    else if (s.sec & kSecWpa2) ap.auth = WIFI_AUTH_WPA2_PSK;
    else if (s.sec & kSecWpa) ap.auth = WIFI_AUTH_WPA_PSK;
    else if (s.sec & kSecWep) ap.auth = WIFI_AUTH_WEP;
    else ap.auth = WIFI_AUTH_OPEN;
    ap.b = ap.g = true;
    ap.n = s.n;
    if (s.vendor) strlcpy(ap.vendor, s.vendor, sizeof(ap.vendor));
    ap.randomized = !s.vendor;
    addResult(ap);
  });
  sortResults();
}

void collectResults(int16_t count) {
  clearAll();

  for (int16_t i = 0; i < count; ++i) {
    auto* rec = static_cast<wifi_ap_record_t*>(WiFi.getScanInfoByIndex(i));
    if (!rec) continue;

    Ap ap{};
    memcpy(ap.bssid, rec->bssid, 6);
    // The name is raw bytes from the air: keep it phone-safe (safe_text.h).
    safe_text::copy(ap.ssid, sizeof(ap.ssid), rec->ssid, sizeof(rec->ssid) - 1);
    ap.channel = rec->primary;
    ap.rssi = rec->rssi;
    ap.auth = rec->authmode;
    ap.b = rec->phy_11b;
    ap.g = rec->phy_11g;
    ap.n = rec->phy_11n;
    ap.randomized = oui::isLocallyAdministered(ap.bssid);
    if (!ap.randomized) oui::lookup(ap.bssid, ap.vendor, sizeof(ap.vendor));
    addResult(ap);
  }
  sortResults();
}

// The small part of a result: when, how, how many, and the channel chart.
void fillSummary(JsonObject out) {
  out["scan_id"] = scanId;
  out["running"] = scanning;  // lets a reconnecting phone fix its Scan button
  out["took_ms"] = lastTookMs;
  out["age_s"] = lastScanAtMs ? (millis() - lastScanAtMs) / 1000 : 0;
  out["passive"] = scanPassive;
  out["count"] = results.size();
  JsonArray chs = out["channels"].to<JsonArray>();
  for (int i = 0; i < kChannels; ++i) {
    JsonObject c = chs.add<JsonObject>();
    c["ch"] = i + 1;
    c["aps"] = channels[i].aps;
    c["strongest"] = channels[i].aps ? channels[i].strongest : 0;
    c["load"] = serialized(String(channels[i].load, 2));
  }
}

// One page of networks, strongest first: {from} to from+kPage, then "next".
void fillPage(JsonObject out, size_t from) {
  JsonArray aps = out["aps"].to<JsonArray>();
  char mac[18];
  const size_t to = std::min(results.size(), from + kPage);
  for (size_t i = from; i < to; ++i) {
    const Ap& ap = results[i];
    JsonObject o = aps.add<JsonObject>();
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", ap.bssid[0],
             ap.bssid[1], ap.bssid[2], ap.bssid[3], ap.bssid[4], ap.bssid[5]);
    o["ssid"] = ap.ssid;
    o["hidden"] = ap.ssid[0] == '\0';
    o["bssid"] = mac;
    o["ch"] = ap.channel;
    o["rssi"] = ap.rssi;
    o["auth"] = authName(ap.auth);
    String phy;
    if (ap.b) phy += 'b';
    if (ap.g) phy += 'g';
    if (ap.n) phy += 'n';
    o["phy"] = phy;
    o["vendor"] = ap.vendor;
    o["randomized"] = ap.randomized;
  }
  if (to < results.size()) out["next"] = to;
}

void emitState() {
  bus::emit("wifi.scan.state", [](JsonObject d) {
    d["running"] = scanning;
    d["passive"] = scanPassive;
  });
}

const char* startScan(JsonVariantConst params, JsonObject out) {
  if (scanning) return "a scan is already running";
  // Both use the radio's scan engine; one at a time (rules in radio.cpp).
  // Monitor mode lends the radio for the few seconds a scan takes and
  // resumes listening afterwards.
  if (const char* why = radio::request(radio::User::Scan)) return why;
  if (sniffer::running()) {
    sniffer::stop();
    packet_monitor::announceState();
  }

  scanPassive = params["passive"] | true;
  uint32_t dwell = params["dwell_ms"] | kDefaultDwellMs;
  dwell = std::min(std::max(dwell, kMinDwellMs), kMaxDwellMs);

  scanDoneEvent = false;
  demoScan = demo::enabled();
  if (!demoScan) {
    // async = true: returns at once; update() checks for the finish.
    // show_hidden = true: include networks that hide their name.
    const int16_t r = WiFi.scanNetworks(true, true, scanPassive, dwell);
    if (r == WIFI_SCAN_FAILED) return "scan failed to start";
  }
  // Demo mode: the radio does not scan at all (not even an "active" scan,
  // which would transmit). update() lists the demo world after a pause.

  scanning = true;
  scanStartedMs = millis();
  // Our own safety net: every channel, plus time back on the hotspot's
  // channel between them, plus slack.
  scanDeadlineMs = scanStartedMs + kChannels * (dwell + 120) + 5000;
  if (demoScan) scanDeadlineMs = scanStartedMs + kChannels * (dwell + 120);
  ledBefore = statusLed->pattern();
  statusLed->setPattern(StatusLed::Pattern::Busy);
  LOGI("scan", "%s scan started (%lu ms per channel)",
       scanPassive ? "passive" : "active", static_cast<unsigned long>(dwell));
  emitState();

  out["started"] = true;
  out["passive"] = scanPassive;
  out["dwell_ms"] = dwell;
  return nullptr;
}

}  // namespace

void begin(StatusLed& led) {
  statusLed = &led;
  // Runs on the WiFi event task after the core has stored the results.
  WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t) { scanDoneEvent = true; },
               ARDUINO_EVENT_WIFI_SCAN_DONE);
  bus::registerCommand("wifi.scan",
                       "Scan for access points {passive=true, dwell_ms=150}",
                       startScan);
  bus::registerCommand("wifi.scan.last", "Most recent scan results {from=0} (16 per page, then {from: next})",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         fillSummary(out);
                         fillPage(out, params["from"] | 0u);
                         return nullptr;
                       });
}

void update() {
  if (!scanning) return;

  if (demoScan) {
    if (static_cast<int32_t>(millis() - scanDeadlineMs) < 0) return;
    scanning = demoScan = false;
    statusLed->setPattern(ledBefore);
    lastTookMs = millis() - scanStartedMs;
    lastScanAtMs = millis();
    collectDemo();
    scanId++;
    LOGI("scan", "found %u networks in %lu ms (demo)", static_cast<unsigned>(results.size()),
         static_cast<unsigned long>(lastTookMs));
    emitState();
    bus::emit("wifi.scan.result", fillSummary);  // networks: wifi.scan.last pages
    return;
  }

  // Why not just poll WiFi.scanComplete()? In this Arduino core it gives up
  // after 20 x dwell time, which an active scan sharing the radio with the
  // hotspot can exceed. So we wait for the driver's "scan done" event.
  const bool timedOut = static_cast<int32_t>(millis() - scanDeadlineMs) >= 0;
  if (!scanDoneEvent && !timedOut) return;
  const int16_t n = scanDoneEvent ? WiFi.scanComplete() : WIFI_SCAN_FAILED;
  if (!scanDoneEvent) esp_wifi_scan_stop();  // give up on a stuck scan

  scanning = false;
  statusLed->setPattern(ledBefore);
  lastTookMs = millis() - scanStartedMs;
  lastScanAtMs = millis();

  if (n < 0) {
    LOGW("scan", "scan failed (%d)", n);
    results.clear();
  } else {
    collectResults(n);
    LOGI("scan", "found %d networks in %lu ms", n,
         static_cast<unsigned long>(lastTookMs));
  }
  WiFi.scanDelete();  // free the driver's copy of the results
  scanId++;

  emitState();
  bus::emit("wifi.scan.result", fillSummary);  // networks: wifi.scan.last pages
}

bool running() { return scanning; }

int neighbours(uint8_t channel, const char* ownSsid, uint32_t maxAgeMs) {
  if (lastScanAtMs == 0 || scanning || millis() - lastScanAtMs > maxAgeMs) return -1;
  int n = 0;
  for (const Ap& ap : results) {
    // The same name is your own network (extra routers of a mesh, an
    // extender), not a neighbour.
    if (ownSsid && ownSsid[0] && strcmp(ap.ssid, ownSsid) == 0) continue;
    if (chk::overlaps(ap.channel, channel)) ++n;
  }
  return n;
}

void clearResults() {
  clearAll();
  scanId++;
  lastScanAtMs = lastTookMs = 0;
}

uint16_t scanCount() { return scanId; }

uint32_t resultsAgeMs() { return lastScanAtMs ? millis() - lastScanAtMs : 0; }

size_t resultCount() { return results.size(); }

bool resultAt(size_t i, Seen& out) {
  if (i >= results.size()) return false;
  const Ap& a = results[i];
  memcpy(out.bssid, a.bssid, 6);
  memcpy(out.ssid, a.ssid, sizeof(out.ssid));
  out.channel = a.channel;
  out.rssi = a.rssi;
  out.open = a.auth == WIFI_AUTH_OPEN;
  return true;
}

}  // namespace wifi_scanner
