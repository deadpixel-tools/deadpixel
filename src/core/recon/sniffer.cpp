// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/sniffer.h"

#include <WiFi.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>

#include <stddef.h>

#include <vector>

#include "core/log.h"
#include "core/radio.h"
#include "core/recon/ble_scanner.h"
#include "core/recon/demo.h"
#include "hal/board.h"

namespace sniffer {
namespace {

// Frames wait here between the radio's callback and loop(). A byte ring
// buffer stores each frame at its real size (a 32-byte data-frame header
// takes 32 bytes, not the 512 of a fixed slot), so 8 KB holds as many
// frames as the old 17 KB queue of 32 full-size slots usually did.
// See docs/architecture-review.md, fix 3.
constexpr size_t kRingBytes = board::kFrameQueueBytes;  // board profile
constexpr size_t kHeaderBytes = offsetof(Frame, data);
constexpr uint16_t kMinDwellMs = 100;  // a beacon interval is ~102 ms
// Longest the radio may stay away from the hotspot's channel in one go.
// While it is away the phone hears no beacons and its packets go unanswered;
// much more than this and phones start dropping the connection.
constexpr uint16_t kMaxDwellMs = 400;
// Time back on the hotspot's channel between passes, so the phone gets
// beacons and the WebSocket gets to send.
constexpr uint32_t kHomeGapMs = 150;
// The same gap while Bluetooth is scanning AND a phone is on the hotspot.
// Bluetooth takes half of the time at home too (ble_scanner.cpp), so with
// 150 ms the phone's live link got so little air time that replies took
// 5-14 s and the phone kept showing RECONNECTING. Longer gaps make the
// sweep slower (each channel comes round less often) but keep the phone
// usable. With no phone connected the sweep runs at full speed.
constexpr uint32_t kHomeGapBusyMs = 450;

Config cfg;
bool active = false;
bool scanInFlight = false;
volatile bool scanDone = false;
uint8_t sweepChannel = 0;   // last channel visited by the sweep
uint32_t nextPassMs = 0;    // earliest millis() for the next pass
uint8_t ourMac[6];

std::vector<Consumer> consumers;
RingbufHandle_t ring = nullptr;
Frame scratch;  // loop() side: one frame copied out of the ring at a time

// Throws away everything waiting in the ring (call from loop() only).
void drainRing() {
  if (!ring) return;
  size_t size;
  while (void* item = xRingbufferReceive(ring, &size, 0)) vRingbufferReturnItem(ring, item);
}

Counters counters;
portMUX_TYPE countersLock = portMUX_INITIALIZER_UNLOCKED;

bool sameMac(const uint8_t* a) { return memcmp(a, ourMac, 6) == 0; }

// ---------------------------------------------------------------------------
// Runs on the WiFi driver's task for EVERY frame. Keep it short: count,
// maybe copy, return. No logging, no allocation, no waiting.
// ---------------------------------------------------------------------------
void onFrame(void* buf, wifi_promiscuous_pkt_type_t type) {
  const auto* pkt = static_cast<const wifi_promiscuous_pkt_t*>(buf);
  const uint8_t* p = pkt->payload;
  uint16_t len = pkt->rx_ctrl.sig_len;
  len = len > 4 ? len - 4 : 0;  // drop the 4-byte checksum (FCS)

  Kind kind;
  switch (type) {
    case WIFI_PKT_MGMT: kind = Kind::Mgmt; break;
    case WIFI_PKT_CTRL: kind = Kind::Ctrl; break;
    case WIFI_PKT_DATA: kind = Kind::Data; break;
    default:            kind = Kind::Misc; break;
  }
  const uint8_t subtype = len >= 1 ? (p[0] >> 4) & 0x0F : 0;
  const uint8_t ch = pkt->rx_ctrl.channel;

  // Addresses: addr1 at 4, addr2 at 10, addr3 at 16 (if the frame has them).
  bool own = false;
  if (len >= 10 && sameMac(p + 4)) own = true;
  if (len >= 16 && sameMac(p + 10)) own = true;
  if (kind != Kind::Ctrl && len >= 22 && sameMac(p + 16)) own = true;

  portENTER_CRITICAL(&countersLock);
  counters.total++;
  if (own) counters.own++;
  switch (kind) {
    case Kind::Mgmt: counters.mgmt[subtype]++; break;
    case Kind::Ctrl: counters.ctrl++; break;
    case Kind::Data: counters.data++; break;
    case Kind::Misc: counters.misc++; break;
  }
  if (ch >= 1 && ch <= kChannels) counters.perChannel[ch]++;
  counters.rssiSum += pkt->rx_ctrl.rssi;
  portEXIT_CRITICAL(&countersLock);

  if (!ring || consumers.empty()) return;

  // Tools mostly care about management frames (beacons, probes...); for
  // data/control frames the header is enough.
  const uint16_t want = kind == Kind::Mgmt ? kCaptureMax : 32;
  const uint16_t captured = len < want ? len : want;
  // Reserve exactly the bytes this frame needs and fill them in place: no
  // big Frame on the WiFi task's stack, no second copy.
  void* slot = nullptr;
  if (xRingbufferSendAcquire(ring, &slot, kHeaderBytes + captured, 0) != pdTRUE || !slot) {
    portENTER_CRITICAL(&countersLock);
    counters.queueDrops++;
    portEXIT_CRITICAL(&countersLock);
    return;
  }
  Frame* f = static_cast<Frame*>(slot);
  f->ms = millis();
  f->rssi = pkt->rx_ctrl.rssi;
  f->channel = ch;
  f->kind = kind;
  f->subtype = subtype;
  f->own = own;
  f->length = len;
  f->captured = captured;
  memcpy(f->data, p, captured);
  xRingbufferSendComplete(ring, slot);
}

// Next channel for the sweep. The hotspot's own channel is skipped: the
// radio sits there between every pass anyway, so it is always heard.
uint8_t home = 1;          // hotspot channel, read when sniffing starts

uint8_t nextSweepChannel() {
  do {
    sweepChannel = sweepChannel % kChannels + 1;
  } while (sweepChannel == home);
  return sweepChannel;
}

// Starts one listen-only scan pass on ONE channel. One channel per pass
// (rather than all 13 in one scan) keeps each trip away from the hotspot
// short, so the phone stays connected and the live feed keeps flowing.
bool startScanPass() {
  wifi_scan_config_t sc;
  memset(&sc, 0, sizeof(sc));
  sc.channel = cfg.sweep ? nextSweepChannel() : cfg.channel;
  sc.show_hidden = true;
  sc.scan_type = WIFI_SCAN_TYPE_PASSIVE;  // never sends probe requests
  sc.scan_time.passive = cfg.dwellMs;
  scanDone = false;
  if (esp_wifi_scan_start(&sc, false) != ESP_OK) return false;
  scanInFlight = true;
  return true;
}

// Sitting on the hotspot's own channel needs no scanning at all.
bool needsScanning() { return cfg.sweep || cfg.channel != home; }

}  // namespace

void begin() {
  if (!ring) ring = xRingbufferCreate(kRingBytes, RINGBUF_TYPE_NOSPLIT);
  WiFi.softAPmacAddress(ourMac);
  // Stage 7: joining a network can move the hotspot. Come home to the new
  // channel from the next pass on (and sweep the old one like any other).
  radio::onHomeChange([](uint8_t, uint8_t to) { home = to; });

  // The scan-done event fires for every sweep pass (and for wifi.scan).
  WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t) { scanDone = true; },
               ARDUINO_EVENT_WIFI_SCAN_DONE);
}

void addConsumer(Consumer consumer) { consumers.push_back(std::move(consumer)); }

// Tracked by radio.* (read from the hotspot's own config: the radio itself
// may be tuned anywhere during a scan).
uint8_t homeChannel() { return radio::homeChannel(); }

const char* start(const Config& requested) {
  if (active) return "the sniffer is already running";
  if (!requested.sweep &&
      (requested.channel < 1 || requested.channel > kChannels)) {
    return "channel must be 1-13";
  }
  cfg = requested;
  home = homeChannel();  // read before any scan moves the radio
  cfg.dwellMs = constrain(cfg.dwellMs, kMinDwellMs, kMaxDwellMs);

  // Demo mode: the radio stays out of it entirely (no promiscuous mode, no
  // scan passes). demo.cpp feeds made-up frames in through inject().
  if (demo::enabled()) {
    drainRing();
    active = true;
    scanInFlight = false;
    LOGI("sniff", "listening to the DEMO world (radio not used)");
    return nullptr;
  }

  // Only frames we can classify; MISC (e.g. malformed) is still counted.
  wifi_promiscuous_filter_t filter = {
      .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA |
                     WIFI_PROMIS_FILTER_MASK_CTRL};
  wifi_promiscuous_filter_t ctrlFilter = {.filter_mask = WIFI_PROMIS_CTRL_FILTER_MASK_ALL};
  esp_wifi_set_promiscuous_filter(&filter);
  esp_wifi_set_promiscuous_ctrl_filter(&ctrlFilter);
  esp_wifi_set_promiscuous_rx_cb(onFrame);
  if (esp_wifi_set_promiscuous(true) != ESP_OK) return "promiscuous mode failed";

  drainRing();
  active = true;
  scanInFlight = false;
  sweepChannel = 0;
  nextPassMs = millis();
  if (needsScanning() && !startScanPass()) {
    stop();
    return "could not start channel hopping (is a WiFi scan running?)";
  }

  if (cfg.sweep) {
    LOGI("sniff", "sniffing all channels, %u ms each", cfg.dwellMs);
  } else {
    LOGI("sniff", "sniffing channel %u", cfg.channel);
  }
  return nullptr;
}

void stop() {
  if (!active) return;
  active = false;
  if (demo::enabled() && !scanInFlight) {
    LOGI("sniff", "sniffer stopped");
    return;
  }
  if (scanInFlight) esp_wifi_scan_stop();
  scanInFlight = false;
  esp_wifi_set_promiscuous(false);
  WiFi.scanDelete();  // free results the core collected from our passes
  LOGI("sniff", "sniffer stopped");
}

bool running() { return active; }

const Config& config() { return cfg; }

void snapshot(Counters& out) {
  portENTER_CRITICAL(&countersLock);
  out = counters;
  portEXIT_CRITICAL(&countersLock);
}

void inject(const Frame& f) {
  if (!active) return;
  portENTER_CRITICAL(&countersLock);
  counters.total++;
  switch (f.kind) {
    case Kind::Mgmt: counters.mgmt[f.subtype & 0x0F]++; break;
    case Kind::Ctrl: counters.ctrl++; break;
    case Kind::Data: counters.data++; break;
    case Kind::Misc: counters.misc++; break;
  }
  if (f.channel >= 1 && f.channel <= kChannels) counters.perChannel[f.channel]++;
  counters.rssiSum += f.rssi;
  portEXIT_CRITICAL(&countersLock);
  for (const Consumer& c : consumers) c(f);
}

void update() {
  // Hand queued frames to the tools (bounded, so loop() stays responsive).
  for (int i = 0; ring && i < 24; ++i) {
    size_t size = 0;
    void* item = xRingbufferReceive(ring, &size, 0);
    if (!item) break;
    // Copy out and hand the space straight back, so the radio can refill
    // the ring while the tools work.
    memcpy(&scratch, item, size < sizeof(scratch) ? size : sizeof(scratch));
    vRingbufferReturnItem(ring, item);
    for (const Consumer& c : consumers) c(scratch);
  }

  if (!active || !needsScanning() || demo::enabled()) return;
  if (scanInFlight && scanDone) {
    scanInFlight = false;
    // The Arduino core stores each pass's AP list; free it, we don't need it.
    WiFi.scanDelete();
    // Go home for a moment: the phone gets beacons, the WebSocket sends.
    const bool busy = ble::running() && WiFi.softAPgetStationNum() > 0;
    nextPassMs = millis() + (busy ? kHomeGapBusyMs : kHomeGapMs);
  }
  // A phone is loading the web page: stay home until it has it (radio.h).
  if (!scanInFlight && radio::homeHeld()) return;
  if (!scanInFlight && (int32_t)(millis() - nextPassMs) >= 0) startScanPass();
}

}  // namespace sniffer
