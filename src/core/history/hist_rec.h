// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// hist_rec.h: what one saved history record looks like on flash (Stage 8).
//
// A session file (/d/h/<number>.dph) is one 64-byte header followed by
// 64-byte records, one per thing heard: an access point, a WiFi client, a
// Bluetooth device or an alert. Every few minutes the history module writes
// the records whose "last seen" moved on. A record that is already in the
// file is overwritten in place (same slot), so a router heard all day costs
// 64 bytes, not 64 bytes every five minutes.
//
// Times are milliseconds since power-up (millis()), the same clock the device
// tables use. The header keeps the wall-clock time of power-up once a phone
// has set the clock, so exports can turn them into real dates.
//
// Pure data and small helpers, no Arduino calls: the PC unit tests use it
// (test/common/test_hist_rec). Little-endian like the ESP32 and every PC.

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "core/safe_text.h"

namespace hist {

enum Kind : uint8_t { kAp = 1, kClient = 2, kBle = 3, kAlert = 4 };

// Flag bits (Rec::flags); the meaning depends on the kind.
enum : uint8_t {
  kFlagHidden = 1,     // AP: beacon left the name out
  kFlagWps = 2,        // AP: WPS on
  kFlagRevealed = 4,   // AP: hidden name learned
  kFlagLinked = 1,     // client: seen talking to an access point (link = its BSSID)
  kFlagRandom = 1,     // BLE: random address; client: locally administered MAC
  kFlagRead = 1,       // alert: seen on a phone
};

constexpr size_t kNameLen = 36;

#pragma pack(push, 1)
struct Rec {
  uint8_t kind;        // Kind
  uint8_t flags;
  uint8_t mac[6];      // BSSID / MAC / BLE address / alert's BSSID (zeros if none)
  uint32_t first;      // millis() first heard
  uint32_t last;       // millis() last heard
  int8_t rssi;         // best signal (AP), last signal (client, BLE, alert)
  uint8_t channel;     // 0 = unknown
  uint8_t sec;         // AP: security bits (devices::Sec); BLE: ble_adv::Kind; alert: severity
  uint8_t extra;       // BLE: tracker state; alert: monitor kind number
  uint8_t link[6];     // client: its access point's BSSID
  uint16_t count;      // beacons / frames / adverts / alert count (stops at 65535)
  char name[kNameLen]; // SSID, a probed name, BLE name or the alert's SSID; NUL-ended
};

struct Header {
  char magic[4];          // "DPH1"
  uint8_t version;        // 1
  uint8_t recSize;        // sizeof(Rec)
  int16_t tzMin;          // phone's offset from UTC, minutes
  int64_t epochMsAtBoot;  // wall clock at millis() == 0; 0 = never set this session
  uint8_t reserved[48];
};
#pragma pack(pop)

static_assert(sizeof(Rec) == 64, "history record must stay 64 bytes");
static_assert(sizeof(Header) == 64, "history header must stay 64 bytes");

constexpr uint8_t kVersion = 1;

inline void initHeader(Header& h) {
  memset(&h, 0, sizeof(h));
  memcpy(h.magic, "DPH1", 4);
  h.version = kVersion;
  h.recSize = sizeof(Rec);
}

inline bool headerOk(const Header& h) {
  return memcmp(h.magic, "DPH1", 4) == 0 && h.version == kVersion && h.recSize == sizeof(Rec);
}

// Copies at most kNameLen - 1 bytes and always NUL-ends.
inline void setName(Rec& r, const char* s) {
  memset(r.name, 0, sizeof(r.name));
  if (!s) return;
  size_t n = strlen(s);
  if (n > kNameLen - 1) n = kNameLen - 1;
  memcpy(r.name, s, n);
  safe_text::trimTail(r.name);  // a cut must not split a UTF-8 character
}

inline uint16_t clip16(uint32_t v) { return v > 0xFFFF ? 0xFFFF : static_cast<uint16_t>(v); }

// --- Slots -------------------------------------------------------------------
// Each table entry keeps a uint16_t "slot": where its record sits in the
// current session file. 0 = not written yet (so a zeroed entry is right).
// The top 4 bits are the session's generation (1..15), the low 12 bits the
// record number + 1, so after "Clear history" or a new session every old slot
// reads as "not written" without touching the tables.
constexpr uint16_t kMaxRecords = 4094;

inline uint16_t makeSlot(uint8_t gen, uint16_t index) {
  return static_cast<uint16_t>(((gen & 0x0F) << 12) | ((index + 1) & 0x0FFF));
}

// Record number for `slot` in generation `gen`, or -1 if it isn't one.
inline int slotIndex(uint16_t slot, uint8_t gen) {
  if (slot == 0 || (slot >> 12) != (gen & 0x0F)) return -1;
  return static_cast<int>(slot & 0x0FFF) - 1;
}

inline uint8_t nextGen(uint8_t gen) { return gen >= 15 ? 1 : gen + 1; }

}  // namespace hist
