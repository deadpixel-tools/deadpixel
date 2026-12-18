// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/trusted.h"

#include <Preferences.h>

#include "core/bus.h"
#include "core/log.h"
#include "core/recon/devices.h"
#include "core/recon/fingerprint.h"

// The fingerprint keeps its own copy of the security bits (so it can be
// tested without the device table); they must match.
constexpr int secBit(int v) { return v; }  // plain ints: no enum-compare warning
static_assert(secBit(fp::kWep) == secBit(devices::kSecWep) && secBit(fp::kWpa) == secBit(devices::kSecWpa) &&
                  secBit(fp::kWpa2) == secBit(devices::kSecWpa2) &&
                  secBit(fp::kWpa3) == secBit(devices::kSecWpa3) &&
                  secBit(fp::kEnterprise) == secBit(devices::kSecEnterprise) &&
                  secBit(fp::kOwe) == secBit(devices::kSecOwe),
              "fingerprint security bits must match devices::kSec*");

namespace trusted {
namespace {

struct Entry {
  uint8_t bssid[6];
  char ssid[33];
};

// Real list (saved in NVS) and demo mode's list (RAM only); see names.cpp.
Entry realEntries[kMax];
size_t realCount = 0;
Entry demoEntries[4];
size_t demoCount = 0;
Entry* entries = realEntries;
size_t* countPtr = &realCount;
size_t& count() { return *countPtr; }
bool demoOn = false;
Preferences prefs;
constexpr const char* kNamespace = "dp_trust";
constexpr const char* kKey = "all";
// "What changed": how each trusted radio normally looks, one 8-byte record
// per entry, in the same order as `entries`. A separate key, so the `all`
// blob written by older firmware is read unchanged.
constexpr const char* kFpKey = "fp";
fp::Fingerprint realFp[kMax];
fp::Fingerprint demoFp[sizeof(demoEntries) / sizeof(Entry)];
fp::Fingerprint* fps = realFp;
// A change must show in this many beacons in a row before it counts.
constexpr uint8_t kInARow = 3;
// What the radio looks like now (RAM only, rebuilt from beacons).
struct Live {
  fp::Streak streak;
  fp::Fingerprint seen;  // last value seen kInARow times in a row
  uint32_t seenMs;
};
Live live[kMax];

void saveFp() {
  if (demoOn) return;
  if (count() == 0) prefs.remove(kFpKey);
  else prefs.putBytes(kFpKey, fps, count() * sizeof(fp::Fingerprint));
}

void save() {
  if (demoOn) return;  // the demo list is never saved
  // putBytes() refuses zero bytes, so an empty list removes the key.
  if (count() == 0) prefs.remove(kKey);
  else prefs.putBytes(kKey, entries, count() * sizeof(Entry));
  saveFp();
}

int indexOf(const uint8_t bssid[6]) {
  for (size_t i = 0; i < count(); ++i) {
    if (memcmp(entries[i].bssid, bssid, 6) == 0) return static_cast<int>(i);
  }
  return -1;
}

fp::Fingerprint fromAp(const devices::Ap& a) {
  return fp::make(a.sec, a.pmfRequired, a.pmfCapable, a.wps, a.channel, a.country);
}

// {sec, pmf, wps, ch, country}: a fingerprint for the phone.
void fillFp(const fp::Fingerprint& f, JsonObject o) {
  char s[24];
  fp::secLabel(f.sec, s, sizeof(s));
  o["sec"] = s;
  o["pmf"] = (f.flags & fp::kPmfRequired) ? "required" : (f.flags & fp::kPmfCapable) ? "optional" : "off";
  o["wps"] = (f.flags & fp::kWps) != 0;
  if (f.channel) o["ch"] = f.channel;
  if (f.country[0]) {
    // Not const: ArduinoJson keeps only a pointer to a const char[] (it
    // takes it for a string literal), and `cc` is gone after this block.
    char cc[3] = {f.country[0], f.country[1], '\0'};
    o["country"] = cc;
  }
}

// Names of the bits in fp::compare(), for the phone.
void fillChanges(uint8_t diff, JsonArray out) {
  if (diff & fp::kSecDown) out.add("security_down");
  if (diff & fp::kSecUp) out.add("security_up");
  if (diff & fp::kWpsOn) out.add("wps_on");
  if (diff & fp::kChannel) out.add("channel");
  if (diff & fp::kCountry) out.add("country");
}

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

Entry* find(const uint8_t bssid[6]) {
  for (size_t i = 0; i < count(); ++i) {
    if (memcmp(entries[i].bssid, bssid, 6) == 0) return &entries[i];
  }
  return nullptr;
}

void announce(const char* mac, const char* ssid, bool on) {
  bus::emit("trust.changed", [&](JsonObject d) {
    d["bssid"] = mac;
    d["ssid"] = ssid;
    d["trusted"] = on;
  });
}

const char* addCmd(JsonVariantConst params, JsonObject out) {
  uint8_t bssid[6];
  if (!parseMac(params["bssid"] | "", bssid)) return "bssid must look like aa:bb:cc:dd:ee:ff";
  // The name comes from what DeadPixel heard, not from the phone, so a
  // trusted entry always matches what is really on the air.
  const devices::Ap* a = devices::findAccessPoint(bssid);
  if (!a) return "haven't heard that network yet; listen on the Devices tab first";
  if (!a->ssid[0]) return "that network's name hasn't been seen yet (it's hidden)";
  char m[18];
  macStr(bssid, m);
  if (Entry* e = find(bssid)) {
    strlcpy(e->ssid, a->ssid, sizeof(e->ssid));  // renamed router
    // Trusted before fingerprints existed: tapping Trust again takes one now.
    const size_t i = static_cast<size_t>(e - entries);
    if (!fp::valid(fps[i])) fps[i] = fromAp(*a);
  } else {
    if (count() >= (demoOn ? sizeof(demoEntries) / sizeof(Entry) : kMax)) {
      return "trusted list is full; remove one first";
    }
    memcpy(entries[count()].bssid, bssid, 6);
    strlcpy(entries[count()].ssid, a->ssid, sizeof(entries[count()].ssid));
    // "Normal" is how it looks right now, as you trust it.
    fps[count()] = fromAp(*a);
    live[count()] = Live{};
    ++count();
  }
  save();
  LOGI("trust", "trusted %s (\"%s\")", m, a->ssid);
  announce(m, a->ssid, true);
  out["bssid"] = m;
  out["ssid"] = a->ssid;
  return nullptr;
}

const char* removeCmd(JsonVariantConst params, JsonObject out) {
  uint8_t bssid[6];
  if (!parseMac(params["bssid"] | "", bssid)) return "bssid must look like aa:bb:cc:dd:ee:ff";
  char m[18];
  macStr(bssid, m);
  out["bssid"] = m;
  Entry* e = find(bssid);
  if (!e) return nullptr;  // already not trusted: nothing to do
  char ssid[33];
  strlcpy(ssid, e->ssid, sizeof(ssid));
  const size_t i = static_cast<size_t>(e - entries);
  const size_t last = --count();
  entries[i] = entries[last];
  fps[i] = fps[last];
  live[i] = live[last];
  save();
  LOGI("trust", "no longer trusting %s", m);
  announce(m, ssid, false);
  return nullptr;
}

}  // namespace

// "That's fine, update normal": how the radio looks now becomes normal.
// (norm.accept lives in normal.cpp, which also handles untrusted networks.)
const char* accept(const uint8_t bssid[6], JsonObject out) {
  const int i = indexOf(bssid);
  if (i < 0) return "that network isn't one you trusted";
  if (!fp::valid(live[i].seen)) return "haven't heard it clearly yet; listen on the Devices tab first";
  char m[18];
  macStr(bssid, m);
  fps[i] = live[i].seen;
  saveFp();
  LOGI("trust", "new normal for %s", m);
  out["bssid"] = m;
  fillFp(fps[i], out["normal"].to<JsonObject>());
  return nullptr;
}


void begin() {
  prefs.begin(kNamespace, false);
  // isKey() first: getBytesLength() logs an error when nothing is saved yet.
  const size_t bytes = prefs.isKey(kKey) ? prefs.getBytesLength(kKey) : 0;
  if (bytes && bytes % sizeof(Entry) == 0 && bytes <= sizeof(realEntries)) {
    prefs.getBytes(kKey, entries, bytes);
    count() = bytes / sizeof(Entry);
    for (size_t i = 0; i < count(); ++i) entries[i].ssid[32] = '\0';
  }
  // Fingerprints: boards updated from firmware without them have none (or
  // fewer than entries); those radios get one from their next beacons.
  memset(realFp, 0, sizeof(realFp));
  const size_t fpBytes = prefs.isKey(kFpKey) ? prefs.getBytesLength(kFpKey) : 0;
  if (fpBytes && fpBytes % sizeof(fp::Fingerprint) == 0 &&
      fpBytes <= count() * sizeof(fp::Fingerprint)) {
    prefs.getBytes(kFpKey, realFp, fpBytes);
  }
  memset(live, 0, sizeof(live));
  LOGI("trust", "%u trusted network radio(s) loaded", static_cast<unsigned>(count()));

  bus::registerCommand("trust.add", "Trust an access point as yours {bssid}", addCmd);
  bus::registerCommand("trust.remove", "Stop trusting an access point {bssid}", removeCmd);
  bus::registerCommand("trust.list", "Trusted access points",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         JsonArray a = out["trusted"].to<JsonArray>();
                         for (size_t i = 0; i < count(); ++i) {
                           char m[18];
                           macStr(entries[i].bssid, m);
                           JsonObject o = a.add<JsonObject>();
                           o["bssid"] = m;
                           o["ssid"] = entries[i].ssid;
                           if (fp::valid(fps[i])) fillFp(fps[i], o["normal"].to<JsonObject>());
                         }
                         out["max"] = kMax;
                         return nullptr;
                       });
}

void useDemo(bool on) {
  demoOn = on;
  demoCount = 0;
  entries = on ? demoEntries : realEntries;
  countPtr = on ? &demoCount : &realCount;
  fps = on ? demoFp : realFp;
  memset(demoFp, 0, sizeof(demoFp));
  memset(live, 0, sizeof(live));
}

void demoAdd(const uint8_t bssid[6], const char* ssid) {
  if (!demoOn || demoCount >= sizeof(demoEntries) / sizeof(Entry)) return;
  memcpy(demoEntries[demoCount].bssid, bssid, 6);
  strlcpy(demoEntries[demoCount].ssid, ssid, sizeof(demoEntries[demoCount].ssid));
  demoFp[demoCount] = fp::Fingerprint{};  // taken from its first beacons
  live[demoCount] = Live{};
  demoCount++;
}

bool hasBssid(const uint8_t bssid[6]) { return find(bssid) != nullptr; }

bool hasSsid(const char* ssid) {
  if (!ssid || !ssid[0]) return false;
  for (size_t i = 0; i < count(); ++i) {
    if (strcmp(entries[i].ssid, ssid) == 0) return true;
  }
  return false;
}

bool sameMaker(const char* ssid, const uint8_t bssid[6]) {
  for (size_t i = 0; i < count(); ++i) {
    const uint8_t* t = entries[i].bssid;
    if (strcmp(entries[i].ssid, ssid) != 0) continue;
    // Ignore the "locally administered" bit (0x02): routers often flip it to
    // make extra addresses for their other radios.
    if ((t[0] & 0xFD) == (bssid[0] & 0xFD) && t[1] == bssid[1] && t[2] == bssid[2]) return true;
  }
  return false;
}

}  // namespace trusted

namespace trusted {

void onBeacon(const uint8_t bssid[6], const fp::Fingerprint& sample, uint32_t now) {
  if (count() == 0) return;  // the usual case: nothing to compare
  const int i = indexOf(bssid);
  if (i < 0) return;
  Live& l = live[i];
  fp::feed(l.streak, sample, kInARow);
  if (l.streak.n < kInARow) return;  // not steady yet
  l.seen = l.streak.value;
  l.seenMs = now;
  if (!fp::valid(fps[i])) {
    // Trusted before fingerprints existed (or a demo radio): the first
    // steady look becomes normal. The one automatic NVS write, once per radio.
    fps[i] = l.seen;
    saveFp();
    char m[18];
    macStr(bssid, m);
    LOGI("trust", "took the normal look of %s (\"%s\")", m, entries[i].ssid);
  }
}

size_t size() { return count(); }

bool watch(size_t i, Watch& out) {
  if (i >= count()) return false;
  memcpy(out.bssid, entries[i].bssid, 6);
  out.ssid = entries[i].ssid;
  out.normal = fps[i];
  out.seen = live[i].seen;
  out.seenMs = live[i].seenMs;
  return true;
}

void fillNormal(const uint8_t bssid[6], JsonObject out) {
  const int i = indexOf(bssid);
  if (i < 0 || !fp::valid(fps[i])) return;
  fillFp(fps[i], out["normal"].to<JsonObject>());
  if (fp::valid(live[i].seen)) {
    fillChanges(fp::compare(fps[i], live[i].seen), out["changed"].to<JsonArray>());
  }
}

}  // namespace trusted
