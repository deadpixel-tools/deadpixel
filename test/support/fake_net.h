// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// PC fakes of the joined network (station.*) and the passive LAN watcher
// (lan_watch.*), for tests that compile normal.cpp. Include once, after
// fakes.cpp and normal.cpp. Tests set:
//   fakenet::joined = true;  fakenet::ssid = "HomeNet";
//   fakenet::macs = {...};   (the devices the LAN watcher "heard")

#pragma once

#include <array>
#include <string>
#include <vector>

#include "core/net/lan_watch.h"
#include "core/net/station.h"
#include "core/recon/normal.h"

namespace fakenet {
inline bool joined = false;
inline std::string ssid = "HomeNet";
inline std::vector<std::array<uint8_t, 6>> macs;
inline void reset() {
  joined = false;
  ssid = "HomeNet";
  macs.clear();
}
}  // namespace fakenet

namespace station {
bool joined() { return fakenet::joined; }
void view(View& out) {
  memset(&out, 0, sizeof(out));
  out.state = fakenet::joined ? "joined" : "off";
  strlcpy(out.ssid, fakenet::ssid.c_str(), sizeof(out.ssid));
  out.error = "";
}
}  // namespace station

namespace lan_watch {
size_t copyMacs(uint8_t (*out)[6], size_t max) {
  size_t n = 0;
  for (const auto& m : fakenet::macs) {
    if (n == max) break;
    memcpy(out[n++], m.data(), 6);
  }
  return n;
}
size_t countNew() {
  size_t n = 0;
  for (const auto& m : fakenet::macs) n += normal::lanIsNew(m.data()) ? 1 : 0;
  return n;
}
}  // namespace lan_watch
