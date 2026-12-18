// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// WiFi.h for HOST-SIDE tests only: the hotspot's address and name, which the
// detectors compare frames against. Nothing here touches a radio.

#pragma once

#include <Arduino.h>

namespace fake {
// DeadPixel's own hotspot, as the tests see it.
constexpr uint8_t kOurMac[6] = {0x24, 0x6f, 0x28, 0x11, 0x22, 0x33};
constexpr const char* kOurSsid = "DeadPixel-TEST";
}  // namespace fake

struct FakeWiFi {
  uint8_t* softAPmacAddress(uint8_t* mac) {
    memcpy(mac, fake::kOurMac, 6);
    return mac;
  }
  String softAPSSID() { return String(fake::kOurSsid); }
};
extern FakeWiFi WiFi;
