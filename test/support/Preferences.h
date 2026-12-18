// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// Preferences.h for HOST-SIDE tests only: an in-memory stand-in for the
// ESP32's NVS key/value store, so code that saves settings can be tested
// without flash. fake::clearPrefs() empties it between tests.

#pragma once

#include <Arduino.h>

#include <map>
#include <vector>

namespace fake {
using PrefStore = std::map<std::string, std::vector<uint8_t>>;
PrefStore& prefStore();
inline void clearPrefs() { prefStore().clear(); }
}  // namespace fake

class Preferences {
 public:
  bool begin(const char* ns, bool /*readOnly*/ = false) {
    ns_ = ns;
    return true;
  }
  bool isKey(const char* key) { return fake::prefStore().count(k(key)) != 0; }
  size_t getBytesLength(const char* key) {
    auto it = fake::prefStore().find(k(key));
    return it == fake::prefStore().end() ? 0 : it->second.size();
  }
  size_t getBytes(const char* key, void* buf, size_t len) {
    auto it = fake::prefStore().find(k(key));
    if (it == fake::prefStore().end()) return 0;
    const size_t n = std::min(len, it->second.size());
    memcpy(buf, it->second.data(), n);
    return n;
  }
  size_t putBytes(const char* key, const void* buf, size_t len) {
    if (!len) return 0;
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    fake::prefStore()[k(key)] = std::vector<uint8_t>(p, p + len);
    return len;
  }
  bool remove(const char* key) { return fake::prefStore().erase(k(key)) != 0; }
  String getString(const char* key, const String& def = String()) {
    auto it = fake::prefStore().find(k(key));
    if (it == fake::prefStore().end()) return def;
    return String(std::string(it->second.begin(), it->second.end()));
  }
  // Like the ESP32 one: copies into `out` (with the terminating zero),
  // returns the bytes written including it, 0 if missing or too long.
  size_t getString(const char* key, char* out, size_t maxLen) {
    auto it = fake::prefStore().find(k(key));
    if (it == fake::prefStore().end() || it->second.size() + 1 > maxLen) return 0;
    memcpy(out, it->second.data(), it->second.size());
    out[it->second.size()] = '\0';
    return it->second.size() + 1;
  }
  size_t putString(const char* key, const char* value) {
    const size_t n = strlen(value);
    fake::prefStore()[k(key)] = std::vector<uint8_t>(value, value + n);
    return n ? n : 1;
  }
  size_t putString(const char* key, const String& value) { return putString(key, value.c_str()); }
  bool getBool(const char* key, bool def = false) {
    auto it = fake::prefStore().find(k(key));
    return it == fake::prefStore().end() || it->second.empty() ? def : it->second[0] != 0;
  }
  size_t putBool(const char* key, bool value) {
    fake::prefStore()[k(key)] = std::vector<uint8_t>{static_cast<uint8_t>(value ? 1 : 0)};
    return 1;
  }

  uint8_t getUChar(const char* key, uint8_t def = 0) {
    auto it = fake::prefStore().find(k(key));
    return it == fake::prefStore().end() || it->second.empty() ? def : it->second[0];
  }
  size_t putUChar(const char* key, uint8_t value) {
    fake::prefStore()[k(key)] = std::vector<uint8_t>{value};
    return 1;
  }

 private:
  std::string k(const char* key) const { return ns_ + "/" + key; }
  std::string ns_;
};
