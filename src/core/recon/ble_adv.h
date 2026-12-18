// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// ble_adv.h: reads Bluetooth Low Energy advertisements. Pure parsing, no
// radio: the scanner (ble_scanner.*) and demo mode both feed it raw bytes.
//
// What an advertisement is: a BLE device that wants to be found shouts a
// short packet (at most 31 bytes of payload in "legacy" advertising) a few
// times a second on three special channels (37, 38, 39). Anyone listening
// hears it; nobody has to answer. That's what DeadPixel does: it listens.
//
// The payload is a chain of "AD structures", each laid out as
//
//     [length] [type] [data ...]      length counts type + data
//
// e.g. 02 01 06 = flags (type 0x01) = 0x06, or 05 09 'P' 'i' 'x' 'l' = the
// complete name "Pixl". This file walks that chain and keeps the parts we
// show: name, flags, 16-bit service UUIDs, manufacturer data (with its
// 2-byte company ID), service data, TX power and appearance. Then it guesses
// what kind of device it is from well-known patterns (trackers, beacons,
// phones), which is where tracker detection starts.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ble_adv {

constexpr size_t kNameMax = 24;    // bytes kept of a device name (+ NUL)
constexpr size_t kMfrMax = 12;     // bytes kept of manufacturer data
constexpr size_t kUuidMax = 4;     // 16-bit service UUIDs kept
constexpr int8_t kNoTxPower = 127;

// What we think a device is. Guesses from public advertisement formats, so
// the UI always says "likely".
enum class Kind : uint8_t {
  Unknown = 0,
  FindMy,        // Apple Find My network accessory (AirTag or third-party)
  DultTracker,   // any tracker using the joint Apple/Google "DULT" format
  FindHub,       // Google Find Hub (Find My Device) network tracker
  SmartTag,      // Samsung SmartTag / SmartThings Find
  Tile,          // Tile tracker
  IBeacon,       // Apple iBeacon format beacon
  Eddystone,     // Google Eddystone beacon (UID / URL / TLM / EID)
  AppleDevice,   // iPhone, Mac, AirPods... (Apple "Continuity" messages)
  MicrosoftDevice,  // Windows PC or accessory (Swift Pair / CDP)
  FastPair,      // Google Fast Pair accessory (earbuds, speakers)
  Named,         // nothing recognised, but it tells us its name
};

// For trackers: is it with its owner? Trackers advertise differently when
// they have been away from the owner's phone for a while ("separated"),
// so that other people's phones can find them. A separated tracker that
// keeps showing up wherever you go is the classic "am I being tracked?" sign.
enum class TrackerState : uint8_t { NotTracker = 0, Unknown, NearOwner, Separated };

struct Info {
  char name[kNameMax + 1];
  bool nameComplete;
  bool hasFlags;
  uint8_t flags;
  uint16_t uuids[kUuidMax];  // 16-bit service UUIDs (from lists or service data)
  uint8_t uuidCount;
  bool hasMfr;
  uint16_t company;          // Bluetooth SIG company ID of the manufacturer data
  uint8_t mfr[kMfrMax];      // manufacturer data after the company ID
  uint8_t mfrLen;            // bytes in mfr[] (kept)
  uint8_t mfrTotal;          // bytes it really had
  int8_t txPower;            // kNoTxPower if absent
  uint16_t appearance;       // 0 if absent
  uint8_t dultNetwork;       // DULT trackers: which finding network (1 Apple, 2 Google, ...)
  Kind kind;
  TrackerState tracker;
};

// Parses `len` bytes of advertising (and/or scan response) data.
void parse(const uint8_t* data, size_t len, Info& out);

// Short labels for the phone and the log.
const char* kindName(Kind k);   // machine name, e.g. "findmy"
const char* kindLabel(Kind k);  // e.g. "Apple Find My tracker"
const char* trackerName(TrackerState s);  // "near_owner", "separated", ...
bool isTracker(Kind k);

// Bluetooth SIG company name for the IDs we know, else nullptr.
const char* companyName(uint16_t id);

// Address types. In BLE an address is "public" (burned in, has a maker
// prefix like WiFi) or "random". Random ones come in three flavours, told
// apart by the top two bits of the first byte as written (aa:...):
//   11 static: random but fixed until the device reboots or is reset
//   01 resolvable private (RPA): changes every few minutes; only devices
//      that hold the owner's key can tell it's the same device
//   00 non-resolvable: changes and can't be linked by anyone
enum class AddrType : uint8_t { Public, RandomStatic, Resolvable, NonResolvable, RandomOther };
AddrType addrType(const uint8_t addr[6], bool isRandom);
const char* addrTypeName(AddrType t);

}  // namespace ble_adv
