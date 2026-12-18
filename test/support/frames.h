// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// frames.h: builds 802.11 frames in memory for HOST-SIDE tests, the same
// way demo mode does on the board. Only used to feed the receive-side tools;
// nothing here is (or could be) transmitted.

#pragma once

#include <Arduino.h>

#include <initializer_list>

#include "core/recon/sniffer.h"

namespace frames {

constexpr uint8_t kBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

struct Mac {
  uint8_t b[6];
  operator const uint8_t*() const { return b; }
};

// A made-up address: maker prefix + last byte. Prefix 0x02... is "locally
// administered" (random); use a real-looking prefix when a test needs one.
inline Mac mac(uint8_t p0, uint8_t p1, uint8_t p2, uint8_t last) { return Mac{{p0, p1, p2, 0x00, 0x00, last}}; }

inline void macStr(const uint8_t* m, char out[18]) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

class Builder {
 public:
  // Management frame header: frame control (type/subtype), three addresses.
  Builder& mgmt(uint8_t subtype, const uint8_t* a1, const uint8_t* a2, const uint8_t* a3) {
    reset(sniffer::Kind::Mgmt, subtype);
    f_.data[0] = subtype << 4;
    addrs(a1, a2, a3);
    return *this;
  }
  // Data frame. toDs: client -> AP; fromDs: AP -> client.
  Builder& data(bool toDs, bool fromDs, const uint8_t* a1, const uint8_t* a2, const uint8_t* a3) {
    reset(sniffer::Kind::Data, 0);
    f_.data[0] = 0x08;
    f_.data[1] = (toDs ? 0x01 : 0) | (fromDs ? 0x02 : 0);
    addrs(a1, a2, a3);
    return *this;
  }
  // Beacon / probe response fixed fields: timestamp, interval, capability.
  Builder& apFixed(uint16_t intervalTu, uint16_t capability) {
    p_ += 8;
    put16(intervalTu);
    put16(capability);
    return *this;
  }
  Builder& bytes(const uint8_t* d, size_t n) {
    memcpy(f_.data + p_, d, n);
    p_ += n;
    return *this;
  }
  Builder& u8(uint8_t v) {
    f_.data[p_++] = v;
    return *this;
  }
  Builder& put16(uint16_t v) {
    f_.data[p_++] = v & 0xFF;
    f_.data[p_++] = v >> 8;
    return *this;
  }
  // One information element: [id][len][data].
  Builder& ie(uint8_t id, const uint8_t* d, uint8_t n) {
    f_.data[p_++] = id;
    f_.data[p_++] = n;
    if (n) memcpy(f_.data + p_, d, n);
    p_ += n;
    return *this;
  }
  Builder& ssid(const char* name) {
    return ie(0, reinterpret_cast<const uint8_t*>(name), static_cast<uint8_t>(strlen(name)));
  }
  Builder& channelIe(uint8_t ch) { return ie(3, &ch, 1); }
  // RSN element with the given key-management suite types and capability.
  Builder& rsn(std::initializer_list<uint8_t> akms, uint16_t caps = 0) {
    uint8_t r[40] = {1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4};
    uint8_t n = 12;
    r[n++] = static_cast<uint8_t>(akms.size());
    r[n++] = 0;
    for (uint8_t a : akms) {
      r[n++] = 0x00; r[n++] = 0x0f; r[n++] = 0xac; r[n++] = a;
    }
    r[n++] = caps & 0xFF;
    r[n++] = caps >> 8;
    return ie(48, r, n);
  }
  Builder& at(uint32_t ms) {
    f_.ms = ms;
    return *this;
  }
  Builder& on(uint8_t ch) {
    f_.channel = ch;
    return *this;
  }
  Builder& rssi(int8_t r) {
    f_.rssi = r;
    return *this;
  }
  Builder& own(bool o = true) {
    f_.own = o;
    return *this;
  }
  const sniffer::Frame& frame() {
    f_.captured = f_.length = static_cast<uint16_t>(p_);
    return f_;
  }

 private:
  void reset(sniffer::Kind kind, uint8_t subtype) {
    memset(&f_, 0, sizeof(f_));
    f_.ms = millis();
    f_.rssi = -50;
    f_.channel = 6;
    f_.kind = kind;
    f_.subtype = subtype;
    p_ = 24;
  }
  void addrs(const uint8_t* a1, const uint8_t* a2, const uint8_t* a3) {
    memcpy(f_.data + 4, a1, 6);
    memcpy(f_.data + 10, a2, 6);
    memcpy(f_.data + 16, a3, 6);
  }
  sniffer::Frame f_{};
  size_t p_ = 24;
};

// Capability bits.
constexpr uint16_t kCapEss = 0x0001;
constexpr uint16_t kCapPrivacy = 0x0010;

// A beacon for `bssid` named `name` on channel `ch`. Security: pass RSN AKMs
// (2 = WPA2-PSK, 8 = WPA3-SAE, 1 = Enterprise, 18 = OWE), or none + privacy
// for WEP, or none for open.
inline const sniffer::Frame& beacon(Builder& b, const uint8_t* bssid, const char* name, uint8_t ch,
                                    std::initializer_list<uint8_t> akms = {}, bool privacy = false) {
  b.mgmt(sniffer::kBeacon, kBroadcast, bssid, bssid).on(ch).apFixed(100, kCapEss | (privacy || akms.size() ? kCapPrivacy : 0));
  b.ssid(name).channelIe(ch);
  if (akms.size()) b.rsn(akms);
  return b.frame();
}

inline const sniffer::Frame& probeResponse(Builder& b, const uint8_t* bssid, const uint8_t* client,
                                           const char* name, uint8_t ch) {
  b.mgmt(sniffer::kProbeResp, client, bssid, bssid).on(ch).apFixed(100, kCapEss);
  b.ssid(name).channelIe(ch);
  return b.frame();
}

inline const sniffer::Frame& deauth(Builder& b, const uint8_t* bssid, const uint8_t* target = kBroadcast,
                                    uint8_t subtype = sniffer::kDeauth, uint16_t reason = 7) {
  b.mgmt(subtype, target, bssid, bssid).put16(reason);
  return b.frame();
}

}  // namespace frames
