// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/demo_ble.h"

#include <Arduino.h>
#include <esp_random.h>

#include "core/recon/ble_scanner.h"

namespace demo_ble {
namespace {

// Address flavours (top two bits of the first byte, see ble_adv.h).
enum Addr : uint8_t { kStatic, kRpa, kNrpa };

struct WorldDev {
  const char* name;     // nullptr = doesn't say its name
  Addr addr;
  bool connectable;
  int8_t base;          // typical signal, dBm
  uint16_t everyMs;     // how often it advertises (roughly)
  uint32_t fromS;       // appears this many seconds into the scan
  uint16_t rotateS;     // private address changes this often (0 = never)
  uint8_t shape;        // which payload to build, see build()
};

enum Shape : uint8_t {
  kBand, kEarbuds, kPhone, kLaptop, kIBeacon, kEddystone, kFindMySep, kFindMyNear, kSmartTag,
  kDultNear, kSilent,
};

// The made-up crowd. Names are invented; nothing here is a real product.
constexpr WorldDev kWorld[] = {
    {"Neon Band 4", kStatic, true, -62, 400, 0, 0, kBand},
    {"Gridline Buds", kStatic, true, -55, 300, 0, 0, kEarbuds},
    {nullptr, kRpa, true, -58, 300, 0, 90, kPhone},              // a phone
    {"LAB-PC-07", kRpa, true, -71, 600, 0, 0, kLaptop},
    {nullptr, kNrpa, false, -80, 800, 0, 0, kIBeacon},           // shop beacon
    {nullptr, kNrpa, false, -84, 1000, 0, 0, kEddystone},
    {nullptr, kStatic, false, -66, 1000, 20, 0, kFindMySep},     // the scene
    {nullptr, kRpa, false, -73, 1000, 0, 180, kFindMyNear},
    {nullptr, kRpa, false, -77, 1000, 0, 0, kSmartTag},
    {nullptr, kRpa, false, -79, 1000, 0, 0, kDultNear},
    {nullptr, kNrpa, false, -88, 1000, 0, 0, kSilent},
};
constexpr size_t kCount = sizeof(kWorld) / sizeof(kWorld[0]);

bool built = false;
uint32_t startMs = 0;
uint8_t addrs[kCount][6];
uint32_t rotatedAt[kCount];  // seconds
uint32_t nextAt[kCount];     // ms since start
uint8_t key[25];             // the separated tracker's made-up public key

void newAddr(size_t i) {
  uint8_t* a = addrs[i];
  esp_fill_random(a, 6);
  const uint8_t top = kWorld[i].addr == kStatic ? 0xC0 : kWorld[i].addr == kRpa ? 0x40 : 0x00;
  a[0] = (a[0] & 0x3F) | top;
}

void build() {
  for (size_t i = 0; i < kCount; ++i) {
    newAddr(i);
    rotatedAt[i] = 0;
    nextAt[i] = esp_random() % 1000;
  }
  esp_fill_random(key, sizeof(key));
  key[0] = 0x10;  // status byte
  startMs = millis();
  built = true;
}

// Appends one AD structure [len][type][data] to buf.
size_t ad(uint8_t* buf, size_t at, uint8_t type, const uint8_t* data, size_t n) {
  if (at + 2 + n > 31) return at;
  buf[at] = static_cast<uint8_t>(n + 1);
  buf[at + 1] = type;
  memcpy(buf + at + 2, data, n);
  return at + 2 + n;
}

size_t flags(uint8_t* buf, size_t at) {
  const uint8_t f = 0x06;  // LE general discoverable, no classic Bluetooth
  return ad(buf, at, 0x01, &f, 1);
}

size_t name(uint8_t* buf, size_t at, const char* n) {
  return ad(buf, at, 0x09, reinterpret_cast<const uint8_t*>(n), strlen(n));
}

size_t payload(size_t i, uint8_t* b) {
  const WorldDev& w = kWorld[i];
  size_t n = 0;
  switch (w.shape) {
    case kBand: {
      n = flags(b, n);
      const uint8_t svc[] = {0x0D, 0x18};  // heart rate service 0x180D
      n = ad(b, n, 0x03, svc, sizeof(svc));
      n = name(b, n, w.name);
      break;
    }
    case kEarbuds: {
      n = flags(b, n);
      const uint8_t fp[] = {0x2C, 0xFE, 0x5A, 0x1D, 0x07};  // Fast Pair service data
      n = ad(b, n, 0x16, fp, sizeof(fp));
      n = name(b, n, w.name);
      break;
    }
    case kPhone: {
      n = flags(b, n);
      // Apple "nearby info" message: type 0x10, length 5, made-up payload.
      uint8_t m[] = {0x4C, 0x00, 0x10, 0x05, 0x01, 0x18, 0, 0, 0};
      esp_fill_random(m + 6, 3);
      n = ad(b, n, 0xFF, m, sizeof(m));
      break;
    }
    case kLaptop: {
      // Microsoft "Swift Pair" style beacon, made-up bytes.
      const uint8_t m[] = {0x06, 0x00, 0x03, 0x00, 0x80};
      n = ad(b, n, 0xFF, m, sizeof(m));
      n = name(b, n, w.name);
      break;
    }
    case kIBeacon: {
      uint8_t m[25] = {0x4C, 0x00, 0x02, 0x15};
      for (int k = 0; k < 16; ++k) m[4 + k] = 0xDE + k;  // made-up UUID
      m[20] = 0x00; m[21] = 0x07;  // major
      m[22] = 0x00; m[23] = 0x2A;  // minor
      m[24] = 0xC5;                // measured power at 1 m: -59 dBm
      n = ad(b, n, 0xFF, m, sizeof(m));
      break;
    }
    case kEddystone: {
      uint8_t s[20] = {0xAA, 0xFE, 0x00, 0xEB};  // UID frame, -21 dBm at 0 m
      for (int k = 4; k < 20; ++k) s[k] = 0x30 + k;
      const uint8_t u[] = {0xAA, 0xFE};
      n = ad(b, n, 0x03, u, sizeof(u));
      n = ad(b, n, 0x16, s, sizeof(s));
      break;
    }
    case kFindMySep: {
      // Find My, away from its owner: type 0x12, length 0x19 (25 bytes).
      uint8_t m[29] = {0x4C, 0x00, 0x12, 0x19};
      memcpy(m + 4, key, sizeof(key));
      n = ad(b, n, 0xFF, m, sizeof(m));
      break;
    }
    case kFindMyNear: {
      uint8_t m[] = {0x4C, 0x00, 0x12, 0x02, 0x00, 0x00};
      esp_fill_random(m + 4, 2);
      n = ad(b, n, 0xFF, m, sizeof(m));
      break;
    }
    case kSmartTag: {
      uint8_t s[] = {0x5A, 0xFD, 0x10, 0, 0, 0, 0, 0, 0, 0};
      esp_fill_random(s + 3, 7);
      n = ad(b, n, 0x16, s, sizeof(s));
      break;
    }
    case kDultNear: {
      const uint8_t s[] = {0xB2, 0xFC, 0x02, 0x01};  // network 2, near owner
      n = ad(b, n, 0x16, s, sizeof(s));
      break;
    }
    case kSilent:
      break;
  }
  return n;
}

// Signal: typical level with a slow wobble and some jitter.
int8_t rssiOf(size_t i, uint32_t ms) {
  const float w = 5.0f * sinf(6.2832f * ms / (25000.0f + i * 4100.0f) + i);
  const int j = static_cast<int>(esp_random() % 7) - 3;
  int v = kWorld[i].base + static_cast<int>(w) + j;
  if (v > -30) v = -30;
  if (v < -98) v = -98;
  return static_cast<int8_t>(v);
}

}  // namespace

void reset() { built = false; }

void tick() {
  if (!built) build();
  const uint32_t ms = millis() - startMs;
  const uint32_t s = ms / 1000;
  uint8_t buf[31];
  for (size_t i = 0; i < kCount; ++i) {
    const WorldDev& w = kWorld[i];
    if (s < w.fromS || ms < nextAt[i]) continue;
    nextAt[i] = ms + w.everyMs + esp_random() % 200;
    if (w.rotateS && s - rotatedAt[i] >= w.rotateS) {
      newAddr(i);  // a private address changes; the old entry goes quiet
      rotatedAt[i] = s;
    }
    const size_t n = payload(i, buf);
    ble::inject(addrs[i], true, w.connectable, rssiOf(i, ms), buf, n);
  }
}

}  // namespace demo_ble
