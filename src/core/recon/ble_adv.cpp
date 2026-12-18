// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/ble_adv.h"

#include <string.h>

#include "core/safe_text.h"

namespace ble_adv {
namespace {

// AD structure types we read (Bluetooth "Assigned Numbers", section 2.3).
constexpr uint8_t kAdFlags = 0x01;
constexpr uint8_t kAdUuid16Some = 0x02;   // incomplete list of 16-bit UUIDs
constexpr uint8_t kAdUuid16All = 0x03;    // complete list of 16-bit UUIDs
constexpr uint8_t kAdNameShort = 0x08;
constexpr uint8_t kAdNameFull = 0x09;
constexpr uint8_t kAdTxPower = 0x0A;
constexpr uint8_t kAdServiceData16 = 0x16;
constexpr uint8_t kAdAppearance = 0x19;
constexpr uint8_t kAdMfr = 0xFF;

// Well-known 16-bit IDs used to recognise device families.
constexpr uint16_t kCompanyApple = 0x004C;
constexpr uint16_t kCompanyMicrosoft = 0x0006;
constexpr uint16_t kUuidDult = 0xFCB2;       // joint Apple/Google unwanted-tracker format
constexpr uint16_t kUuidEddystone = 0xFEAA;  // Eddystone; Google Find Hub uses it too
constexpr uint16_t kUuidSmartTag = 0xFD5A;   // Samsung SmartThings Find
constexpr uint16_t kUuidTileA = 0xFEEC;      // Tile, Inc.
constexpr uint16_t kUuidTileB = 0xFEED;      // Tile, Inc.
constexpr uint16_t kUuidFastPair = 0xFE2C;   // Google Fast Pair

uint16_t le16(const uint8_t* p) { return p[0] | (p[1] << 8); }

void addUuid(Info& out, uint16_t u) {
  for (uint8_t i = 0; i < out.uuidCount; ++i) if (out.uuids[i] == u) return;
  if (out.uuidCount < kUuidMax) out.uuids[out.uuidCount++] = u;
}

bool hasUuid(const Info& in, uint16_t u) {
  for (uint8_t i = 0; i < in.uuidCount; ++i) if (in.uuids[i] == u) return true;
  return false;
}

// Names are whatever the device says: keep valid UTF-8 text only (the
// phone's link breaks on anything else), never cut a character in half.
void copyName(const uint8_t* p, size_t n, char* out) { safe_text::copy(out, kNameMax + 1, p, n); }

// Service data we classify on, remembered while walking the chain.
struct Svc {
  uint16_t uuid;
  uint8_t data[4];
  uint8_t len;
};

void classify(Info& in, const Svc* svc, size_t nSvc) {
  in.kind = Kind::Unknown;
  in.tracker = TrackerState::NotTracker;

  for (size_t i = 0; i < nSvc; ++i) {
    const Svc& s = svc[i];
    // DULT ("Detecting Unwanted Location Trackers", IETF draft by Apple and
    // Google): service data FCB2, then a network ID byte, then a byte whose
    // lowest bit is 1 near the owner and 0 when separated.
    if (s.uuid == kUuidDult && s.len >= 2) {
      in.kind = Kind::DultTracker;
      in.dultNetwork = s.data[0];
      in.tracker = (s.data[1] & 0x01) ? TrackerState::NearOwner : TrackerState::Separated;
      return;
    }
    // Eddystone frames 0x00/0x10/0x20/0x30 are beacons. Google's Find Hub
    // trackers reuse the same service with frame type 0x40, or 0x41 once
    // "unwanted tracking protection" has switched on.
    if (s.uuid == kUuidEddystone && s.len >= 1) {
      if (s.data[0] == 0x40 || s.data[0] == 0x41) {
        in.kind = Kind::FindHub;
        in.tracker = s.data[0] == 0x41 ? TrackerState::Separated : TrackerState::Unknown;
        return;
      }
      in.kind = Kind::Eddystone;
    }
  }

  if (in.hasMfr && in.company == kCompanyApple && in.mfrLen >= 2) {
    // Apple packs typed messages into its manufacturer data:
    // [type][length][payload]. Type 0x12 is the Find My network; its length
    // is 0x19 (25 bytes, the full public key) once the accessory is away
    // from its owner, and 0x02 while it is near. Type 0x02 length 0x15 is
    // an iBeacon. Anything else is an Apple phone, watch, Mac or earbuds.
    const uint8_t type = in.mfr[0], len = in.mfr[1];
    if (type == 0x12) {
      in.kind = Kind::FindMy;
      in.tracker = len == 0x19 ? TrackerState::Separated
                 : len == 0x02 ? TrackerState::NearOwner
                               : TrackerState::Unknown;
      return;
    }
    if (type == 0x02 && len == 0x15) {
      in.kind = Kind::IBeacon;
      return;
    }
    in.kind = Kind::AppleDevice;
    return;
  }
  if (hasUuid(in, kUuidSmartTag)) {
    in.kind = Kind::SmartTag;
    in.tracker = TrackerState::Unknown;
    return;
  }
  if (hasUuid(in, kUuidTileA) || hasUuid(in, kUuidTileB)) {
    in.kind = Kind::Tile;
    in.tracker = TrackerState::Unknown;
    return;
  }
  if (in.kind == Kind::Eddystone) return;
  if (hasUuid(in, kUuidFastPair)) {
    in.kind = Kind::FastPair;
    return;
  }
  if (in.hasMfr && in.company == kCompanyMicrosoft) {
    in.kind = Kind::MicrosoftDevice;
    return;
  }
  if (in.name[0]) in.kind = Kind::Named;
}

}  // namespace

void parse(const uint8_t* data, size_t len, Info& out) {
  memset(&out, 0, sizeof(out));
  out.txPower = kNoTxPower;
  Svc svc[3];
  size_t nSvc = 0;

  size_t i = 0;
  while (i < len) {
    const uint8_t l = data[i];
    if (l == 0) break;                 // padding: the rest is empty
    if (i + 1 + l > len) break;        // truncated or malformed: stop
    const uint8_t type = data[i + 1];
    const uint8_t* p = data + i + 2;   // the structure's data
    const size_t n = l - 1;            // its length
    switch (type) {
      case kAdFlags:
        if (n >= 1) { out.hasFlags = true; out.flags = p[0]; }
        break;
      case kAdUuid16Some:
      case kAdUuid16All:
        for (size_t k = 0; k + 1 < n; k += 2) addUuid(out, le16(p + k));
        break;
      case kAdNameShort:
      case kAdNameFull:
        // A complete name beats a shortened one, whichever comes first.
        if (type == kAdNameFull || !out.nameComplete) {
          copyName(p, n, out.name);
          out.nameComplete = type == kAdNameFull;
        }
        break;
      case kAdTxPower:
        if (n >= 1) out.txPower = static_cast<int8_t>(p[0]);
        break;
      case kAdServiceData16:
        if (n >= 2) {
          const uint16_t u = le16(p);
          addUuid(out, u);
          if (nSvc < 3) {
            svc[nSvc].uuid = u;
            svc[nSvc].len = n - 2 > sizeof(svc[0].data) ? sizeof(svc[0].data) : n - 2;
            memcpy(svc[nSvc].data, p + 2, svc[nSvc].len);
            nSvc++;
          }
        }
        break;
      case kAdAppearance:
        if (n >= 2) out.appearance = le16(p);
        break;
      case kAdMfr:
        if (n >= 2 && !out.hasMfr) {
          out.hasMfr = true;
          out.company = le16(p);
          out.mfrTotal = n - 2;
          out.mfrLen = out.mfrTotal > kMfrMax ? kMfrMax : out.mfrTotal;
          memcpy(out.mfr, p + 2, out.mfrLen);
        }
        break;
      default:
        break;
    }
    i += 1 + l;
  }
  classify(out, svc, nSvc);
}

const char* kindName(Kind k) {
  switch (k) {
    case Kind::FindMy: return "findmy";
    case Kind::DultTracker: return "dult";
    case Kind::FindHub: return "findhub";
    case Kind::SmartTag: return "smarttag";
    case Kind::Tile: return "tile";
    case Kind::IBeacon: return "ibeacon";
    case Kind::Eddystone: return "eddystone";
    case Kind::AppleDevice: return "apple";
    case Kind::MicrosoftDevice: return "microsoft";
    case Kind::FastPair: return "fastpair";
    case Kind::Named: return "named";
    case Kind::Unknown: break;
  }
  return "unknown";
}

const char* kindLabel(Kind k) {
  switch (k) {
    case Kind::FindMy: return "Apple Find My tracker";
    case Kind::DultTracker: return "Location tracker";
    case Kind::FindHub: return "Google Find Hub tracker";
    case Kind::SmartTag: return "Samsung SmartTag";
    case Kind::Tile: return "Tile tracker";
    case Kind::IBeacon: return "iBeacon";
    case Kind::Eddystone: return "Eddystone beacon";
    case Kind::AppleDevice: return "Apple device";
    case Kind::MicrosoftDevice: return "Windows device";
    case Kind::FastPair: return "Fast Pair accessory";
    case Kind::Named: return "Named device";
    case Kind::Unknown: break;
  }
  return "Unknown device";
}

const char* trackerName(TrackerState s) {
  switch (s) {
    case TrackerState::Unknown: return "unknown";
    case TrackerState::NearOwner: return "near_owner";
    case TrackerState::Separated: return "separated";
    case TrackerState::NotTracker: break;
  }
  return "none";
}

bool isTracker(Kind k) {
  return k == Kind::FindMy || k == Kind::DultTracker || k == Kind::FindHub || k == Kind::SmartTag ||
         k == Kind::Tile;
}

const char* companyName(uint16_t id) {
  // A short list of makers you'll meet most often. The full Bluetooth SIG
  // list has thousands; unknown IDs are shown as a number.
  switch (id) {
    case 0x0002: return "Intel";
    case 0x0006: return "Microsoft";
    case 0x000D: return "Texas Instruments";
    case 0x000F: return "Broadcom";
    case 0x004C: return "Apple";
    case 0x0059: return "Nordic Semiconductor";
    case 0x0075: return "Samsung";
    case 0x0087: return "Garmin";
    case 0x009E: return "Bose";
    case 0x00E0: return "Google";
    case 0x012D: return "Sony";
    case 0x02E5: return "Espressif";
    case 0x038F: return "Xiaomi";
  }
  return nullptr;
}

AddrType addrType(const uint8_t addr[6], bool isRandom) {
  if (!isRandom) return AddrType::Public;
  switch (addr[0] >> 6) {
    case 0b11: return AddrType::RandomStatic;
    case 0b01: return AddrType::Resolvable;
    case 0b00: return AddrType::NonResolvable;
  }
  return AddrType::RandomOther;  // 0b10 is reserved
}

const char* addrTypeName(AddrType t) {
  switch (t) {
    case AddrType::Public: return "public";
    case AddrType::RandomStatic: return "random_static";
    case AddrType::Resolvable: return "resolvable";
    case AddrType::NonResolvable: return "non_resolvable";
    case AddrType::RandomOther: break;
  }
  return "random";
}

}  // namespace ble_adv
