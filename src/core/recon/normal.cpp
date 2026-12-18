// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/normal.h"

#include <Preferences.h>

#include "core/bus.h"
#include "core/log.h"
#include "core/net/lan_watch.h"
#include "core/net/station.h"
#include "core/recon/monitor.h"
#include "core/recon/oui.h"
#include "core/radio.h"
#include "core/recon/devices.h"
#include "core/recon/fingerprint.h"
#include "core/recon/sniffer.h"
#include "core/trusted.h"
#include "hal/board.h"

namespace normal {
namespace {

constexpr size_t kMax = board::kMaxAps;  // board profile (64 on Base)
constexpr size_t kPage = 16;
constexpr const char* kNamespace = "dp_norm";
constexpr const char* kKey = "aps";
constexpr const char* kLanKey = "lan";
constexpr const char* kLanSsidKey = "lan_ssid";
constexpr size_t kLanMax = board::kMaxLanHosts;  // 32 on Base

// One list in RAM (~384 B on Base). Demo mode empties it and never saves;
// switching demo mode off reads the saved one back.
uint8_t list[kMax][6];
size_t count = 0;
bool listSet = false;   // "This is normal" was tapped (and not forgotten)
uint32_t setMs = 0;     // when, if it was this boot (0 = before)
bool demoOn = false;
size_t lastNew = SIZE_MAX;  // what phones were last told
Preferences prefs;

// Normal devices on one network (~200 B). Demo mode never joins a network,
// so it needs no list of its own.
uint8_t lanList[kLanMax][6];
size_t lanCount = 0;
bool lanSet = false;
char lanSsid[33] = "";

bool parseMac(const char* s, uint8_t out[6]) {
  unsigned v[6];
  if (!s || sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
    return false;
  }
  for (int i = 0; i < 6; ++i) out[i] = static_cast<uint8_t>(v[i]);
  return true;
}

void macStr(const uint8_t* m, char out[18]) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

void loadLan() {
  lanCount = 0;
  lanSet = false;
  lanSsid[0] = '\0';
  const size_t bytes = prefs.isKey(kLanKey) ? prefs.getBytesLength(kLanKey) : 0;
  if (bytes && bytes % 6 == 0 && bytes <= sizeof(lanList) && prefs.isKey(kLanSsidKey)) {
    prefs.getBytes(kLanKey, lanList, bytes);
    lanCount = bytes / 6;
    prefs.getString(kLanSsidKey, lanSsid, sizeof(lanSsid));
    lanSet = lanSsid[0] != '\0';
  }
}

void saveLan() {
  if (!lanSet || lanCount == 0) {
    prefs.remove(kLanKey);
    prefs.remove(kLanSsidKey);
  } else {
    prefs.putBytes(kLanKey, lanList, lanCount * 6);
    prefs.putString(kLanSsidKey, lanSsid);
  }
}

bool lanKnown(const uint8_t mac[6]) {
  for (size_t i = 0; i < lanCount; ++i) {
    if (memcmp(lanList[i], mac, 6) == 0) return true;
  }
  return false;
}

// The board is on the network the normal-devices list belongs to.
bool onListNetwork() {
  if (!lanSet || !station::joined()) return false;
  station::View v;
  station::view(v);
  return strcmp(v.ssid, lanSsid) == 0;
}

void load() {
  count = 0;
  listSet = false;
  setMs = 0;
  const size_t bytes = prefs.isKey(kKey) ? prefs.getBytesLength(kKey) : 0;
  if (bytes && bytes % 6 == 0 && bytes <= sizeof(list)) {
    prefs.getBytes(kKey, list, bytes);
    count = bytes / 6;
    listSet = true;
  }
}

void save() {
  if (demoOn) return;  // the demo list is never saved
  if (!listSet || count == 0) prefs.remove(kKey);
  else prefs.putBytes(kKey, list, count * 6);
}

size_t countNew() {
  if (!listSet) return 0;
  size_t n = 0;
  devices::forEachAp([&](const devices::Ap& a) {
    if (!known(a.bssid)) n++;
  });
  return n;
}

void fillCounts(JsonObject o) {
  o["set"] = listSet;
  o["networks"] = count;
  o["new_count"] = countNew();
  if (listSet && setMs) o["set_s_ago"] = (millis() - setMs) / 1000;
  JsonObject l = o["lan"].to<JsonObject>();
  l["set"] = lanSet;
  l["devices"] = lanCount;
  if (lanSet) l["ssid"] = lanSsid;
  l["here"] = onListNetwork();
  l["new"] = onListNetwork() ? lan_watch::countNew() : 0;
}

void announce() {
  lastNew = countNew();
  bus::emit("norm.changed", fillCounts);
}

// "These are all mine": the devices on the joined network become normal.
const char* setLanCmd(JsonObject out) {
  if (!station::joined()) return "join your network first (Network tab)";
  const size_t n = lan_watch::copyMacs(lanList, kLanMax);
  if (!n) return "no devices heard yet; wait a minute for them to show up";
  station::View v;
  station::view(v);
  lanCount = n;
  strlcpy(lanSsid, v.ssid, sizeof(lanSsid));
  lanSet = true;
  saveLan();
  LOGI("norm", "normal devices set: %u on \"%s\"", static_cast<unsigned>(lanCount), lanSsid);
  announce();
  fillCounts(out);
  return nullptr;
}

const char* setCmd(JsonVariantConst params, JsonObject out) {
  if (params["lan"] | false) return setLanCmd(out);
  size_t n = 0;
  devices::forEachAp([&](const devices::Ap& a) {
    if (n < kMax) memcpy(list[n++], a.bssid, 6);
  });
  if (!n) return "nothing heard yet; listen on the Devices tab first, somewhere you know";
  count = n;
  listSet = true;
  setMs = millis();
  save();
  LOGI("norm", "normal set: %u network(s)", static_cast<unsigned>(count));
  announce();
  fillCounts(out);
  return nullptr;
}

const char* forgetCmd(JsonVariantConst params, JsonObject out) {
  const bool lanOnly = params["lan"] | false;  // {lan: true}: devices only
  if (!lanOnly) {
    count = 0;
    listSet = false;
    setMs = 0;
    save();
  }
  if (!demoOn) {  // demo mode leaves your real devices alone
    lanCount = 0;
    lanSet = false;
    lanSsid[0] = '\0';
    saveLan();
  }
  LOGI("norm", "normal forgotten");
  announce();
  fillCounts(out);
  return nullptr;
}

// "Mine": one device on the joined network joins normal devices.
const char* acceptMac(const uint8_t mac[6], JsonObject out) {
  if (!station::joined()) return "join your network first (Network tab)";
  station::View v;
  station::view(v);
  if (lanSet && strcmp(v.ssid, lanSsid) != 0) {
    return "normal devices belong to another network; tap These are all mine to start again here";
  }
  if (!lanSet) {  // the first one starts the list for this network
    lanCount = 0;
    strlcpy(lanSsid, v.ssid, sizeof(lanSsid));
    lanSet = true;
  }
  char m[18];
  macStr(mac, m);
  out["mac"] = m;
  if (!lanKnown(mac)) {
    if (lanCount >= kLanMax) return "the normal devices list is full; tap These are all mine to start again";
    memcpy(lanList[lanCount++], mac, 6);
    saveLan();
    LOGI("norm", "%s is one of yours now", m);
    announce();
  }
  fillCounts(out);
  return nullptr;
}

const char* acceptCmd(JsonVariantConst params, JsonObject out) {
  if (params["mac"].is<const char*>()) {
    uint8_t mac[6];
    if (!parseMac(params["mac"] | "", mac)) return "mac must look like aa:bb:cc:dd:ee:ff";
    return acceptMac(mac, out);
  }
  uint8_t bssid[6];
  if (!parseMac(params["bssid"] | "", bssid)) return "bssid must look like aa:bb:cc:dd:ee:ff";
  // Your own trusted radio: its new look becomes its normal.
  if (trusted::hasBssid(bssid)) return trusted::accept(bssid, out);
  // Any other network: add it to normal surroundings.
  if (!listSet) return "nothing is set as normal yet; tap This is normal first";
  char m[18];
  macStr(bssid, m);
  out["bssid"] = m;
  if (!known(bssid)) {
    if (count >= kMax) return "the normal list is full; tap This is normal to start it again";
    memcpy(list[count++], bssid, 6);
    save();
    LOGI("norm", "%s is normal now", m);
    announce();
  }
  fillCounts(out);
  return nullptr;
}

const char* statusCmd(JsonVariantConst params, JsonObject out) {
  const size_t from = params["from"] | 0u;
  fillCounts(out);
  out["listening"] = sniffer::running();
  const char* wait = radio::waitingFor();
  out["waiting"] = (!sniffer::running() && wait) ? wait : "";
  out["trusted"] = trusted::size();
  // Trusted radios that no longer look like their normal.
  JsonArray ch = out["changes"].to<JsonArray>();
  for (size_t i = 0; i < trusted::size(); ++i) {
    trusted::Watch w;
    if (!trusted::watch(i, w)) break;
    if (!fp::compare(w.normal, w.seen)) continue;
    JsonObject o = ch.add<JsonObject>();
    char m[18];
    macStr(w.bssid, m);
    o["bssid"] = m;
    o["ssid"] = w.ssid;
    trusted::fillNormal(w.bssid, o);  // adds normal + changed
  }
  // New networks, 16 per page.
  JsonArray arr = out["new"].to<JsonArray>();
  if (!listSet) return nullptr;
  size_t seen = 0;
  bool more = false;
  devices::forEachAp([&](const devices::Ap& a) {
    if (more || known(a.bssid)) return;
    if (seen++ < from) return;
    if (arr.size() == kPage) {
      more = true;
      return;
    }
    JsonObject o = arr.add<JsonObject>();
    char m[18];
    macStr(a.bssid, m);
    o["bssid"] = m;
    o["ssid"] = a.ssid;
    if (a.hidden) o["hidden"] = true;
    o["ch"] = a.channel;
    o["rssi"] = a.rssi;
    char s[24];
    fp::secLabel(a.sec, s, sizeof(s));
    o["sec"] = s;
    if (a.vendor[0]) o["vendor"] = a.vendor;
    o["first"] = a.firstMs;
  });
  if (more) out["next"] = from + kPage;
  out["now"] = millis();
  return nullptr;
}

}  // namespace

void begin() {
  prefs.begin(kNamespace, false);
  load();
  loadLan();
  LOGI("norm", "normal surroundings: %s (%u network(s))", listSet ? "set" : "not set",
       static_cast<unsigned>(count));
  bus::registerCommand("norm.set", "This is normal: remember the networks heard now {lan?: devices on the joined network}",
                       setCmd);
  bus::registerCommand("norm.forget", "Forget what normal looks like {lan?: only the devices}", forgetCmd);
  bus::registerCommand("norm.accept", "That's fine, update normal {bssid} (trusted radio or new network) or {mac} (device)",
                       acceptCmd);
  bus::registerCommand("norm.status", "What changed: counts, changed routers, new networks {from=0}",
                       statusCmd);
}

void check(uint32_t) {
  if (!listSet) return;
  if (countNew() != lastNew) announce();
}

void useDemo(bool on) {
  demoOn = on;
  if (on) {
    count = 0;
    listSet = false;
    setMs = 0;
  } else {
    load();
  }
  lastNew = SIZE_MAX;
}

bool known(const uint8_t bssid[6]) {
  for (size_t i = 0; i < count; ++i) {
    if (memcmp(list[i], bssid, 6) == 0) return true;
  }
  return false;
}

bool isSet() { return listSet; }

bool lanIsNew(const uint8_t mac[6]) { return onListNetwork() && !lanKnown(mac); }

void onLanDevice(const uint8_t mac[6], const char* vendor) {
  if (!lanIsNew(mac)) return;
  char note[128];
  if (oui::isLocallyAdministered(mac) && !(vendor && vendor[0])) {
    snprintf(note, sizeof(note),
             "a private (randomised) address: often your own phone or laptop after it changed address");
  } else if (vendor && vendor[0]) {
    snprintf(note, sizeof(note), "not seen on this network before; made by %s", vendor);
  } else {
    snprintf(note, sizeof(note), "not seen on this network before; maker unknown");
  }
  monitor::newLanDevice(mac, lanSsid, note);
  announce();
}
size_t newCount() { return countNew(); }

}  // namespace normal
