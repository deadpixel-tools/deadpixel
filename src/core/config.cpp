// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/config.h"

#include <Preferences.h>
#include <algorithm>
#include <string.h>

namespace config {
namespace {

Preferences prefs;
constexpr const char* kNamespace = "deadpixel";
// The user's own hotspot password; missing = use the default. Earlier
// firmware kept a random per-board password under "ap_pass": begin() moves
// it to "ap_pw", so an updated board keeps its own password (and stays
// unlocked) instead of falling back to the shared default.
constexpr const char* kApPassKey = "ap_pw";
constexpr const char* kOldApPassKey = "ap_pass";
constexpr const char* kMonBootKey = "mon_boot";
constexpr const char* kDemoKey = "demo";
constexpr const char* kScreenInvKey = "scr_inv";
constexpr const char* kScreenBriKey = "scr_bri";  // brightness step 0-2
constexpr const char* kScreenOffKey = "scr_off";  // screen-off step 0-3
constexpr const char* kScreenRotKey = "scr_rot";  // 0 landscape, 1 portrait
constexpr const char* kCheckupKey = "chk_on";

bool locked = true;  // see hotspotLocked()

}  // namespace

void begin() {
  prefs.begin(kNamespace, false);
  if (prefs.isKey(kOldApPassKey)) {
    const String old = prefs.getString(kOldApPassKey, "");
    // Only a password the hotspot accepts, and never over one the user
    // has already picked.
    if (!prefs.isKey(kApPassKey) && checkApPassword(old.c_str()) == nullptr) {
      prefs.putString(kApPassKey, old.c_str());
    }
    prefs.remove(kOldApPassKey);
  }
  locked = apPasswordIsDefault();
}

bool hotspotLocked() { return locked; }

const char* checkApPassword(const char* pass) {
  if (!pass) return "password missing";
  const size_t n = strlen(pass);
  if (n < kApPasswordMin) return "password must be at least 8 characters";
  if (n > kApPasswordMax) return "password must be 63 characters or fewer";
  for (size_t i = 0; i < n; ++i) {
    const unsigned char c = static_cast<unsigned char>(pass[i]);
    // WPA2 passphrases are plain ASCII: letters, digits, space and symbols.
    if (c < 0x20 || c > 0x7e) return "use only letters, digits, spaces and plain symbols (no emoji or accents)";
  }
  if (strcmp(pass, kDefaultApPassword) == 0) return "that is the default password, pick a different one";
  return nullptr;
}

String apPassword() {
  if (prefs.isKey(kApPassKey)) {
    String pass = prefs.getString(kApPassKey, "");
    // Belt and braces: a damaged entry must never lock the user out.
    if (pass.length() >= kApPasswordMin && pass.length() <= kApPasswordMax) return pass;
  }
  return kDefaultApPassword;
}

bool apPasswordIsDefault() { return apPassword() == kDefaultApPassword; }

const char* setApPassword(const char* pass) {
  if (const char* why = checkApPassword(pass)) return why;
  if (prefs.putString(kApPassKey, pass) == 0) return "could not save the password";
  return nullptr;
}

void resetApPassword() {
  if (prefs.isKey(kApPassKey)) prefs.remove(kApPassKey);
}

bool monitorOnBoot() { return prefs.getBool(kMonBootKey, false); }

void setMonitorOnBoot(bool on) { prefs.putBool(kMonBootKey, on); }

bool demo() { return prefs.getBool(kDemoKey, false); }

void setDemo(bool on) { prefs.putBool(kDemoKey, on); }

bool checkupOn() { return prefs.getBool(kCheckupKey, false); }

void setCheckupOn(bool on) { prefs.putBool(kCheckupKey, on); }

bool screenInverted(bool fallback) { return prefs.getBool(kScreenInvKey, fallback); }

void setScreenInverted(bool on) { prefs.putBool(kScreenInvKey, on); }

uint8_t screenBrightness() { return std::min<uint8_t>(prefs.getUChar(kScreenBriKey, 2), 2); }
void setScreenBrightness(uint8_t step) { prefs.putUChar(kScreenBriKey, std::min<uint8_t>(step, 2)); }
uint8_t screenTimeout() { return std::min<uint8_t>(prefs.getUChar(kScreenOffKey, 1), 3); }
void setScreenTimeout(uint8_t step) { prefs.putUChar(kScreenOffKey, std::min<uint8_t>(step, 3)); }
// Touch calibration: raw readings at the landscape edges (x0, x1, y0, y1).
bool touchCalibration(int16_t out[4]) {
  return prefs.getBytesLength("scr_cal") == 4 * sizeof(int16_t) && prefs.getBytes("scr_cal", out, 4 * sizeof(int16_t));
}
void setTouchCalibration(const int16_t v[4]) { prefs.putBytes("scr_cal", v, 4 * sizeof(int16_t)); }
void clearTouchCalibration() { prefs.remove("scr_cal"); }
bool screenPortrait() { return prefs.getUChar(kScreenRotKey, 0) == 1; }
void setScreenPortrait(bool on) { prefs.putUChar(kScreenRotKey, on ? 1 : 0); }

}  // namespace config
