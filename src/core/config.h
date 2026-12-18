// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// config.h: settings that survive a reboot, kept in the ESP32's NVS
// (a small key/value store in flash, separate from the firmware and LittleFS).
//
// Holds the hotspot password and a few switches. Stage 11 grows this into
// full config persistence.

#pragma once

#include <Arduino.h>

namespace config {

void begin();

// The SoftAP (hotspot) password.
//
// Every board ships with the same documented default, kDefaultApPassword,
// so a new user can join the hotspot without opening a serial monitor.
// Anyone who has read the README knows it too, so while the hotspot runs on
// the default the board is LOCKED (hotspotLocked()): phones may only set
// their own password, nothing else (core/lockout.h). Their choice is saved
// in NVS and survives reflashing; resetApPassword() (holding BOOT for 5
// seconds, or the button in Settings) goes back to the default and so locks
// the board again.
//
// The hotspot is WPA2, which needs 8 to 63 printable ASCII characters.
constexpr const char* kDefaultApPassword = "deadpixel";
constexpr size_t kApPasswordMin = 8;
constexpr size_t kApPasswordMax = 63;

String apPassword();
bool apPasswordIsDefault();
// true while the hotspot RUNS on the default password: decided once in
// begin(), because a new password only takes effect at the next boot. So
// the few seconds between "saved" and the restart stay locked.
bool hotspotLocked();
// nullptr if `pass` is allowed, otherwise a sentence saying why not.
const char* checkApPassword(const char* pass);
// Saves a new password (checked first; returns the reason on failure). It
// takes effect at the next boot: callers restart the board.
const char* setApPassword(const char* pass);
void resetApPassword();

// Monitor mode (Stage 5): start listening for attacks as soon as the board
// powers up, so it can sit out of sight with no phone connected.
bool monitorOnBoot();
void setMonitorOnBoot(bool on);

// Demo mode (see core/recon/demo.h): kept across reboots, so a restart in
// the middle of a recording never shows the real neighbourhood.
bool demo();
void setDemo(bool on);

// CYD screen: show colours inverted. Some CYD batches' panels come wired
// the other way round, so this is a user switch (More tab); `fallback` is
// the board profile's default until the user picks.
// Network Check-up mode (docs/network-checkup.md). Off until the user
// switches it on in Settings.
bool checkupOn();
void setCheckupOn(bool on);

bool screenInverted(bool fallback);
void setScreenInverted(bool on);
// CYD screen brightness step: 0 low, 1 medium, 2 high (default high).
uint8_t screenBrightness();
void setScreenBrightness(uint8_t step);
// CYD screen-off delay step: 0 = 30 s, 1 = 2 min (default), 2 = 5 min, 3 = never.
uint8_t screenTimeout();
void setScreenTimeout(uint8_t step);
// CYD screen shape: landscape (default) or portrait. NVS key "scr_rot".
// CYD touch calibration (NVS "scr_cal"): raw readings at the landscape
// screen's left, right, top and bottom edges. false = none saved.
bool touchCalibration(int16_t out[4]);
void setTouchCalibration(const int16_t v[4]);
void clearTouchCalibration();
bool screenPortrait();
void setScreenPortrait(bool on);

}  // namespace config
