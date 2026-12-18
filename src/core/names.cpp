// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/names.h"

#include <Preferences.h>

#include "core/bus.h"
#include "core/log.h"

namespace names {
namespace {

struct Entry {
  uint8_t mac[6];
  char name[kNameMax + 1];
};

// Two lists: your real nicknames (saved in NVS) and demo mode's made-up
// ones (RAM only). `entries`/`count` point at whichever is in use, so the
// rest of this file doesn't need to know about demo mode.
Entry realEntries[kMax];
size_t realCount = 0;
Entry demoEntries[8];
size_t demoCount = 0;
Entry* entries = realEntries;
size_t* countPtr = &realCount;
size_t& count() { return *countPtr; }
bool demoOn = false;
Preferences prefs;
constexpr const char* kNamespace = "dp_names";
constexpr const char* kKey = "all";

void save() {
  if (demoOn) return;  // demo nicknames are never saved
  // putBytes() refuses to write zero bytes, so an empty list removes the key
  // (otherwise the last nickname you deleted would come back after a reboot).
  if (count() == 0) prefs.remove(kKey);
  else prefs.putBytes(kKey, entries, count() * sizeof(Entry));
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

Entry* find(const uint8_t mac[6]) {
  for (size_t i = 0; i < count(); ++i) {
    if (memcmp(entries[i].mac, mac, 6) == 0) return &entries[i];
  }
  return nullptr;
}

const char* setCmd(JsonVariantConst params, JsonObject out) {
  uint8_t mac[6];
  if (!parseMac(params["mac"] | "", mac)) return "mac must look like aa:bb:cc:dd:ee:ff";
  const char* raw = params["name"] | "";
  // Trim spaces; cut to kNameMax bytes without splitting a UTF-8 character.
  while (*raw == ' ') ++raw;
  char name[kNameMax + 1];
  size_t n = strlen(raw);
  while (n && raw[n - 1] == ' ') --n;
  if (n > kNameMax) {
    n = kNameMax;
    while (n && (static_cast<uint8_t>(raw[n]) & 0xC0) == 0x80) --n;
  }
  memcpy(name, raw, n);
  name[n] = '\0';

  Entry* e = find(mac);
  if (!n) {  // empty name: remove
    if (e) {
      *e = entries[--count()];
      save();
    }
  } else if (e) {
    strlcpy(e->name, name, sizeof(e->name));
    save();
  } else {
    if (count() >= (demoOn ? sizeof(demoEntries) / sizeof(Entry) : kMax)) {
      return "nickname list is full; remove one first";
    }
    memcpy(entries[count()].mac, mac, 6);
    strlcpy(entries[count()].name, name, sizeof(entries[count()].name));
    ++count();
    save();
  }

  char m[18];
  macStr(mac, m);
  out["mac"] = m;
  out["name"] = name;
  bus::emit("names.changed", [&](JsonObject d) { d["mac"] = m; d["name"] = name; });
  return nullptr;
}

}  // namespace

void begin() {
  prefs.begin(kNamespace, false);
  // isKey() first: getBytesLength() logs an error when nothing is saved yet.
  const size_t bytes = prefs.isKey(kKey) ? prefs.getBytesLength(kKey) : 0;
  if (bytes && bytes % sizeof(Entry) == 0 && bytes <= sizeof(realEntries)) {
    prefs.getBytes(kKey, entries, bytes);
    count() = bytes / sizeof(Entry);
    for (size_t i = 0; i < count(); ++i) entries[i].name[kNameMax] = '\0';
  }
  LOGI("names", "%u nickname(s) loaded", static_cast<unsigned>(count()));

  bus::registerCommand("names.set", "Nickname a device {mac, name; \"\" removes}", setCmd);
  bus::registerCommand("names.list", "All nicknames",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         JsonArray a = out["names"].to<JsonArray>();
                         for (size_t i = 0; i < count(); ++i) {
                           char m[18];
                           macStr(entries[i].mac, m);
                           JsonObject o = a.add<JsonObject>();
                           o["mac"] = m;
                           o["name"] = entries[i].name;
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
}

void demoAdd(const uint8_t mac[6], const char* name) {
  if (!demoOn || demoCount >= sizeof(demoEntries) / sizeof(Entry)) return;
  memcpy(demoEntries[demoCount].mac, mac, 6);
  strlcpy(demoEntries[demoCount].name, name, sizeof(demoEntries[demoCount].name));
  demoCount++;
}

const char* get(const uint8_t mac[6]) {
  const Entry* e = find(mac);
  return e ? e->name : nullptr;
}

}  // namespace names
