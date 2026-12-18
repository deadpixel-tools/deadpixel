// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "transport/wifi_ap.h"

#include <ESPmDNS.h>
#include <WiFi.h>

#include "core/config.h"
#include "core/log.h"

namespace wifi_ap {
namespace {

String apSsid;
constexpr uint8_t kChannel = 1;
constexpr uint8_t kMaxStations = 4;
constexpr const char* kHostname = "deadpixel";
bool mdnsOn = false;

}  // namespace

void setMdns(bool on) {
  if (on == mdnsOn) return;
  if (!on) {
    MDNS.end();
    mdnsOn = false;
    LOGI("wifi", "deadpixel.local paused while on a network (use http://%s/)",
         WiFi.softAPIP().toString().c_str());
    return;
  }
  if (MDNS.begin(kHostname)) {
    MDNS.addService("http", "tcp", 80);
    mdnsOn = true;
    LOGI("wifi", "also reachable as http://%s.local/", kHostname);
  }
}

bool begin() {
  // AP + STA: the hotspot for the phone, plus the station interface, which
  // the ESP32 needs switched on to scan (Stage 2). The station doesn't join
  // any network until Stage 7.
  // Keep WiFi settings in RAM only. By default ESP-IDF also saves the last
  // hotspot and station settings (including a joined network's password)
  // in its own NVS area. DeadPixel sets everything at boot anyway, and the
  // password of a joined network (Stage 7) must live in one place only,
  // core/net/station.cpp, so that Forget really erases it.
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP_STA);

  uint8_t mac[6];
  WiFi.softAPmacAddress(mac);
  char buf[20];
  snprintf(buf, sizeof(buf), "DeadPixel-%02X%02X", mac[4], mac[5]);
  apSsid = buf;

  const String pass = config::apPassword();
  if (!WiFi.softAP(apSsid.c_str(), pass.c_str(), kChannel, 0, kMaxStations)) {
    LOGE("wifi", "failed to start hotspot");
    return false;
  }

  LOGI("wifi", "hotspot '%s' up on channel %u", apSsid.c_str(), kChannel);
  if (config::apPasswordIsDefault()) {
    LOGW("wifi", "hotspot uses the default password (see README); change it in Settings");
  } else {
    LOGI("wifi", "hotspot uses your own password (hold BOOT 5 s to reset it)");
  }
  LOGI("wifi", "open http://%s/ on your phone",
       WiFi.softAPIP().toString().c_str());

  setMdns(true);
  return true;
}

const String& ssid() { return apSsid; }

IPAddress ip() { return WiFi.softAPIP(); }

uint8_t stationCount() { return WiFi.softAPgetStationNum(); }

}  // namespace wifi_ap
