// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// core/lockout.h: who may run which command while the board is LOCKED.
//
// Every board ships with the same hotspot password, `deadpixel`, and it is
// in the README. So while the hotspot still runs on it
// (config::hotspotLocked()), anyone nearby could join. Until the owner sets
// their own password, a phone may only do that: set it. Everything else
// (scans, monitor, Bluetooth, joining a network, Check-up, history and
// exports, restarts) is refused. Holding BOOT for 5 s goes back to the
// default and so locks the board again.
//
// A few commands are wired-only even when unlocked (kWiredOnly): resetting
// the hotspot password must need the board in hand.
//
// Clients wired to the board stay trusted: the serial console (USB) and the
// CYD touchscreen. Reaching them means holding the board, and anyone holding
// it can also press BOOT or reflash it.
//
// Header-only and free of Arduino calls, so the PC unit tests check the
// exact list the firmware uses (test/common/test_lockout).

#pragma once

#include <stdint.h>
#include <string.h>

namespace lockout {

// Bus client ids of the transports wired to the board. Phones on the
// WebSocket get small ids counting up from 1.
constexpr uint32_t kSerialClientId = 0xFFFFFFF0;
constexpr uint32_t kScreenClientId = 0xFFFFFFF1;

inline bool isWired(uint32_t clientId) {
  return clientId == kSerialClientId || clientId == kScreenClientId;
}

// What a phone may still do while locked: say hello (board facts, so the
// page can draw the "set your own password" screen), ping, and read or set
// the hotspot password. Nothing here reads the radio, the network or
// saved data.
constexpr const char* kAllowedWhileLocked[] = {
    "hello",
    "ping",
    "hotspot.status",
    "hotspot.setpass",
};

// The refusal starts with "locked" so the phone can tell it apart.
constexpr const char* kLockedError = "locked: set your own hotspot password first";

// Commands a phone may never run, locked or not. Putting the hotspot back
// on the public default from a phone would let a guest you gave the
// password to re-lock the board and race you to set a new one
// (REVIEW003 N6). Reset needs the board in hand: hold BOOT 5 s, or USB.
constexpr const char* kWiredOnly[] = {
    "hotspot.resetpass",
};

// The refusal starts with "wired" so the phone can tell it apart.
constexpr const char* kWiredOnlyError = "wired only: hold BOOT for 5 s to reset the hotspot password";

// nullptr if `clientId` may run `command` now, otherwise the error to send.
inline const char* refusal(uint32_t clientId, const char* command, bool locked) {
  if (isWired(clientId)) return nullptr;
  if (locked) {
    if (command) {
      for (const char* ok : kAllowedWhileLocked) {
        if (strcmp(ok, command) == 0) return nullptr;
      }
    }
    return kLockedError;
  }
  if (command) {
    for (const char* w : kWiredOnly) {
      if (strcmp(w, command) == 0) return kWiredOnlyError;
    }
  }
  return nullptr;
}

// HTTP paths a phone may not fetch while locked: exports (/x/) and the
// saved-data folder on LittleFS (/d/), which serveStatic would otherwise
// hand out as raw files.
// Also refused: "." and ".." segments, so "//d/..." or "/./d/..." can't
// sneak past the first-folder check.
inline bool pathRefused(const char* path, bool locked) {
  if (!locked) return false;
  if (!path) return true;
  bool first = true;
  const char* p = path;
  while (*p) {
    while (*p == '/') ++p;
    if (!*p) break;
    const char* end = p;
    while (*end && *end != '/') ++end;
    const size_t n = static_cast<size_t>(end - p);
    if ((n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.')) return true;
    if (first && n == 1 && (p[0] == 'd' || p[0] == 'x')) return true;
    first = false;
    p = end;
  }
  return false;
}

// Broadcast events a phone still gets while locked. Only telemetry: the
// page's link watchdog needs it every 2 s, and it carries board numbers
// (uptime, memory, counts), not what the radio heard. Log lines, alerts
// and scan results stay off the air until the board is unlocked.
// Matched on the exact start bus::emit() writes, so a name heard over the
// air can never make another event look like telemetry.
inline bool eventAllowedWhileLocked(const char* json) {
  static constexpr char kTelemetry[] = R"({"type":"evt","event":"telemetry",)";
  return json && strncmp(json, kTelemetry, sizeof(kTelemetry) - 1) == 0;
}

}  // namespace lockout
