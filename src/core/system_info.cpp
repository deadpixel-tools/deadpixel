// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/system_info.h"

#include <esp_mac.h>
#include <esp_system.h>

#include "core/bus.h"
#include "core/config.h"
#include "core/radio.h"
#include "core/recon/demo.h"
#include "core/version.h"
#include "hal/board.h"
#include "transport/web_server.h"

namespace {

const char* resetReasonText(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:  return "power-on";
    case ESP_RST_SW:       return "software restart";
    case ESP_RST_PANIC:    return "crash (panic)";
    // The loop watchdog (core/watchdog.h) or ESP-IDF's own: something hung,
    // and the board restarted itself.
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "froze, restarted by the watchdog";
    case ESP_RST_BROWNOUT: return "brownout (low power)";
    case ESP_RST_DEEPSLEEP: return "wake from deep sleep";
    case ESP_RST_EXT:      return "reset pin";
    default:               return "other";
  }
}

String macString() {
  uint8_t mac[6] = {0};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1],
           mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

}  // namespace

namespace sysinfo {

void printBanner(Print& out) {
  out.println();
  out.println(F("+------------------------------------------+"));
  out.println(F("|  D E A D P I X E L   passive recon       |"));
  out.println(F("+------------------------------------------+"));
  out.printf("  firmware : %s %s\r\n", DP_NAME, DP_VERSION);
  out.printf("  build    : %s %s\r\n", __DATE__, __TIME__);
  out.printf("  target   : %s\r\n", DP_BOARD_NAME);
  out.printf("  chip     : %s rev %d, %d cores @ %lu MHz\r\n",
             ESP.getChipModel(), ESP.getChipRevision(), ESP.getChipCores(),
             static_cast<unsigned long>(ESP.getCpuFreqMHz()));
  out.printf("  flash    : %lu KB\r\n",
             static_cast<unsigned long>(ESP.getFlashChipSize() / 1024));
  out.printf("  heap     : %lu KB free of %lu KB\r\n",
             static_cast<unsigned long>(ESP.getFreeHeap() / 1024),
             static_cast<unsigned long>(ESP.getHeapSize() / 1024));
  out.printf("  mac      : %s\r\n", macString().c_str());
  out.printf("  reset    : %s\r\n", resetReasonText(esp_reset_reason()));
  out.printf("  screen   : %s\r\n", board::kHasScreen ? "yes" : "no");
  out.printf("  tier     : %s (%u APs, %u clients, %u BLE)\r\n", board::kTier,
             static_cast<unsigned>(board::kMaxAps),
             static_cast<unsigned>(board::kMaxClients),
             static_cast<unsigned>(board::kMaxBle));
  out.println(F("--------------------------------------------"));
}

void fillStatic(JsonObject out) {
  out["name"] = DP_NAME;
  out["version"] = DP_VERSION;
  out["build"] = __DATE__ " " __TIME__;
  out["target"] = DP_BOARD_NAME;
  out["chip"] = ESP.getChipModel();
  out["chip_rev"] = ESP.getChipRevision();
  out["cpu_mhz"] = ESP.getCpuFreqMHz();
  out["flash_kb"] = ESP.getFlashChipSize() / 1024;
  out["heap_total"] = ESP.getHeapSize();
  // In demo mode the phone gets a made-up address too: the board's own MAC
  // is also its hotspot's BSSID, which wardriving maps may have recorded.
  out["mac"] = demo::enabled() ? String(demo::boardMac()) : macString();
  out["reset_reason"] = resetReasonText(esp_reset_reason());
  out["screen"] = board::kHasScreen;
  fillCaps(out["caps"].to<JsonObject>());
  out["one_radio"] = radio::oneAtATime();  // heavy radio modes take turns
  out["demo"] = demo::enabled();
  // default_pass: the SAVED password is the shipped default. locked: the
  // hotspot RUNS on it, so phones may only set their own (core/lockout.h);
  // the phone shows the "set your own password" screen.
  out["default_pass"] = config::apPasswordIsDefault();
  out["locked"] = config::hotspotLocked();
}

void fillCaps(JsonObject c) {
  c["tier"] = board::kTier;
  c["label"] = board::kLabel;
  c["screen"] = board::kHasScreen;
  // What the profile promises, checked against what is really fitted: the
  // same board is sold with and without PSRAM (docs/boards.md).
  c["psram_kb"] = board::kHasPsram ? ESP.getPsramSize() / 1024 : 0;
  c["classic_bt"] = board::kHasClassicBt;
  c["ble5"] = board::kHasBle5;
  c["5ghz"] = board::kHas5GHz;
  c["802154"] = board::kHas802154;
  c["native_usb"] = board::kHasNativeUsb;
  c["station"] = board::kHasStation;
  c["radio_together"] = board::kRadioTogether;
  c["max_aps"] = board::kMaxAps;
  c["max_clients"] = board::kMaxClients;
  c["max_ble"] = board::kMaxBle;
  c["max_alerts"] = board::kMaxAlerts;
  c["max_lan_hosts"] = board::kMaxLanHosts;
}

namespace {
constexpr uint32_t kSampleMs = 250;
uint32_t lastSampleMs = 0;
uint32_t largestMin = UINT32_MAX;
}  // namespace

void update() {
  const uint32_t now = millis();
  if (now - lastSampleMs < kSampleMs) return;
  lastSampleMs = now;
  const uint32_t largest = ESP.getMaxAllocHeap();
  if (largest < largestMin) largestMin = largest;
}

void fillDynamic(JsonObject out) {
  out["uptime_s"] = millis() / 1000;
  out["heap_free"] = ESP.getFreeHeap();
  out["heap_min"] = ESP.getMinFreeHeap();
  // Biggest single piece of free memory. If this is much smaller than
  // heap_free, the heap is fragmented: a big JSON reply can fail even though
  // "free" looks fine.
  const uint32_t largest = ESP.getMaxAllocHeap();
  if (largest < largestMin) largestMin = largest;
  out["heap_largest"] = largest;
  // The smallest heap_largest seen since boot (sampled every 250 ms, see
  // update()). Under ~16 KB, 4-5 KB replies start being refused.
  out["heap_largest_min"] = largestMin;
  out["too_large"] = bus::refused();  // replies refused for lack of memory
  out["http_busy"] = web_server::turnedAway();  // page requests turned away, same reason
  out["web_from_lan"] = web_server::closedFromNetwork();  // closed: came over the joined network
  out["web_foreign"] = web_server::notFromOurPage();  // refused: wrong Host/Origin/page token, raw /d/ file
}

}  // namespace sysinfo
