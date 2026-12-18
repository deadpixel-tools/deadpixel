// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/ble_scanner.h"

#include <NimBLEDevice.h>
#include <esp_bt.h>
#include <nvs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "core/bus.h"
#include "core/log.h"
#include "core/recon/ble_adv.h"
#include "core/recon/demo.h"
#include "core/recon/demo_ble.h"
#include "core/recon/monitor.h"
#include "core/recon/oui.h"
#include "core/radio.h"
#include "hal/board.h"

namespace ble {
namespace {

constexpr size_t kMaxDevices = board::kMaxBle;  // board profile
constexpr size_t kQueueLen = 32;
constexpr uint32_t kGapMs = 5 * 60 * 1000;       // a longer silence restarts "with you for"
constexpr uint32_t kFollowMs = 10 * 60 * 1000;   // separated tracker this long -> alert
constexpr uint32_t kDemoFollowMs = 2 * 60 * 1000;  // demo mode: quicker, for videos
constexpr uint32_t kCheckMs = 5000;
constexpr uint32_t kDemoTickMs = 200;

// One advertisement, copied out of the Bluetooth task.
struct Adv {
  uint8_t addr[6];
  bool random;
  bool connectable;
  int8_t rssi;
  uint8_t len;
  uint8_t data[31];  // legacy advertising payload is at most 31 bytes
};

struct Device {
  bool used;
  uint8_t addr[6];
  bool random;
  bool connectable;
  int8_t rssi, best;
  uint32_t first, last;  // millis()
  uint32_t streakStart;  // start of the current run without a 5-minute gap
  uint32_t adverts;
  ble_adv::Info info;
  char maker[OUI_NAME_MAX];  // from the address prefix (public addresses only)
  uint16_t hist;             // where its history record sits (core/history/hist_rec.h)
};

Device devices[kMaxDevices];
uint32_t evicted = 0;  // bumps whenever an entry is replaced or cleared

QueueHandle_t queue = nullptr;
volatile uint32_t drops = 0;    // adverts the queue had no room for
uint32_t advertCount = 0;
bool isRunning = false;   // listening (real radio, or demo feed)
bool stackUp = false;     // NimBLE initialised (see bringDown)
bool scanOn = false;      // the NimBLE scan is actually running
uint32_t lastCheckMs = 0;
uint32_t lastDemoMs = 0;
uint32_t startedMs = 0;

// ---------------------------------------------------------------------------
// Bluetooth side, on the NimBLE stack (a small, BLE-only host; the bigger
// Bluedroid stack ran out of RAM next to the hotspot and web server). The
// callback runs in NimBLE's own task, so it only copies the advertisement
// into the queue; loop() does the rest.
// ---------------------------------------------------------------------------
class ScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice* dev) override {
    Adv a;
    // NimBLE stores addresses least significant byte first; we show and
    // store them the usual way round (aa:bb:... with aa first).
    const uint8_t* n = dev->getAddress().getNative();
    for (int i = 0; i < 6; ++i) a.addr[i] = n[5 - i];
    a.random = dev->getAddressType() != BLE_ADDR_PUBLIC;
    const uint8_t t = dev->getAdvType();
    a.connectable = t == BLE_HCI_ADV_TYPE_ADV_IND || t == BLE_HCI_ADV_TYPE_ADV_DIRECT_IND_HD ||
                    t == BLE_HCI_ADV_TYPE_ADV_DIRECT_IND_LD;
    a.rssi = static_cast<int8_t>(dev->getRSSI());
    const size_t len = dev->getPayloadLength();
    a.len = len > sizeof(a.data) ? sizeof(a.data) : len;
    memcpy(a.data, dev->getPayload(), a.len);
    if (!queue || xQueueSend(queue, &a, 0) != pdTRUE) drops = drops + 1;
  }
};
ScanCallbacks scanCallbacks;

// Brings the Bluetooth stack up (if it isn't already).
const char* bringUp() {
  if (stackUp) return nullptr;
  const uint32_t heapBefore = ESP.getFreeHeap();
  if (heapBefore < 50000) return "not enough free memory for Bluetooth right now";
  // Starts the controller (the part that drives the radio) in BLE-only
  // mode and the NimBLE host on top of it. Built observer-only (see
  // platformio.ini), so this firmware cannot advertise or connect.
  // NimBLE restores saved pairings ("bonds") from NVS namespace
  // nimble_bond at start-up. DeadPixel never pairs, and a leftover entry
  // from other firmware flashed on the board earlier (with a different
  // layout) overflowed its buffer and crashed. So start from an empty one.
  nvs_handle_t h;
  if (nvs_open("nimble_bond", NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_all(h);
    nvs_commit(h);
    nvs_close(h);
  }
  NimBLEDevice::init("");
  stackUp = true;
  LOGI("ble", "Bluetooth stack up, used %u KB of RAM",
       static_cast<unsigned>((heapBefore - ESP.getFreeHeap()) / 1024));
  return nullptr;
}

const char* scanStart() {
  NimBLEScan* scan = NimBLEDevice::getScan();
  // wantDuplicates: report every advert, not just the first, for live signal.
  scan->setAdvertisedDeviceCallbacks(&scanCallbacks, true);
  scan->setActiveScan(false);   // passive: never send a scan request
  scan->setInterval(150);       // ms: listen 30 ms out of every 150 ms,
  scan->setWindow(30);          // leaving the radio to WiFi the rest
  scan->setDuplicateFilter(false);
  scan->setMaxResults(0);       // keep nothing in NimBLE: we have our own table
  if (!scan->start(0, nullptr, false)) return "could not start the scan";  // 0 = until stopped
  scanOn = true;
  return nullptr;
}

void scanStop() {
  if (stackUp && scanOn) NimBLEDevice::getScan()->stop();
  scanOn = false;
}

// Stops the scan and, on one-radio-mode-at-a-time boards, shuts the
// Bluetooth stack down again. Two reasons, both from testing on 2026-12-04:
//  - with the Bluetooth controller loaded (even idle), WiFi listening's
//    channel sweep left the hotspot unable to let phones rejoin until the
//    board restarted;
//  - it hands ~33 KB of RAM back to WiFi listening and the web server.
// The first try called NimBLEDevice::deinit() straight after stopping the
// scan and crashed: one of NimBLE's timers was still queued and fired after
// the stack was gone. So the scan stops first and the stack gets half a
// second to let its timers run out before it is shut down.
void bringDown() {
  scanStop();
  if (!stackUp || !radio::oneAtATime()) return;
  delay(500);
  const uint32_t before = ESP.getFreeHeap();
  NimBLEDevice::deinit(true);
  stackUp = false;
  delay(100);
  LOGI("ble", "Bluetooth stack down, %d KB of RAM back",
       static_cast<int>((static_cast<int32_t>(ESP.getFreeHeap()) - static_cast<int32_t>(before)) / 1024));
}

// Note: the scan is only stopped when the user (or another radio mode)
// stops it. Pausing it for every page load was tried: NimBLE 1.4's
// NimBLEScan::stop() races its own Bluetooth task and corrupted the heap
// when called often (crash dump 2026-12-04).

// ---------------------------------------------------------------------------
// Device table
// ---------------------------------------------------------------------------
Device* find(const uint8_t addr[6]) {
  for (Device& d : devices) if (d.used && memcmp(d.addr, addr, 6) == 0) return &d;
  return nullptr;
}

Device* findOrAdd(const uint8_t addr[6], uint32_t now) {
  if (Device* d = find(addr)) return d;
  Device* slot = nullptr;
  for (Device& d : devices) {
    if (!d.used) { slot = &d; break; }
    if (!slot || d.last < slot->last) slot = &d;  // replace the quietest
  }
  if (slot->used) evicted++;
  memset(slot, 0, sizeof(*slot));
  slot->used = true;
  memcpy(slot->addr, addr, 6);
  slot->first = slot->streakStart = now;
  return slot;
}

// Devices often send different adverts in turn (one with the name, one with
// the maker's data). Keep the richer picture rather than the latest packet.
void merge(Device& d, const ble_adv::Info& in) {
  char name[sizeof(d.info.name)];
  bool nameComplete = d.info.nameComplete;
  strlcpy(name, d.info.name, sizeof(name));
  const bool keepKind = (in.kind == ble_adv::Kind::Unknown || in.kind == ble_adv::Kind::Named) &&
                        d.info.kind != ble_adv::Kind::Unknown && d.info.kind != ble_adv::Kind::Named;
  if (keepKind) {
    // Only take over the plain parts.
    if (in.name[0]) { strlcpy(d.info.name, in.name, sizeof(d.info.name)); d.info.nameComplete = in.nameComplete; }
    if (in.txPower != ble_adv::kNoTxPower) d.info.txPower = in.txPower;
    if (in.appearance) d.info.appearance = in.appearance;
    return;
  }
  d.info = in;
  if (!in.name[0] && name[0]) {
    strlcpy(d.info.name, name, sizeof(d.info.name));
    d.info.nameComplete = nameComplete;
    if (d.info.kind == ble_adv::Kind::Unknown) d.info.kind = ble_adv::Kind::Named;
  }
}

void handle(const Adv& a) {
  const uint32_t now = millis();
  advertCount++;
  Device* d = findOrAdd(a.addr, now);
  if (d->adverts && now - d->last >= kGapMs) d->streakStart = now;  // it went away for a while
  d->random = a.random;
  d->connectable = a.connectable;
  d->rssi = a.rssi;
  if (!d->adverts || a.rssi > d->best) d->best = a.rssi;
  d->last = now;
  d->adverts++;
  ble_adv::Info info;
  ble_adv::parse(a.data, a.len, info);
  merge(*d, info);
  if (!d->random && !d->maker[0] && !demo::enabled()) oui::lookup(d->addr, d->maker, sizeof(d->maker));
}

uint32_t followMs() { return demo::enabled() ? kDemoFollowMs : kFollowMs; }

// Tracker groundwork: a tracker away from its owner that has stayed with us.
void checkTrackers(uint32_t now) {
  for (const Device& d : devices) {
    if (!d.used || d.info.tracker != ble_adv::TrackerState::Separated) continue;
    if (now - d.last > 60000) continue;  // not heard in the last minute
    const uint32_t with = d.last - d.streakStart;
    if (with < followMs()) continue;
    monitor::trackerAlert(d.addr, ble_adv::kindLabel(d.info.kind), d.rssi, with / 60000);
  }
}

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------
void macStr(const uint8_t* m, char out[18]) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

void fillDevice(const Device& d, JsonObject o) {
  char b[18];
  macStr(d.addr, b);
  o["addr"] = b;
  o["at"] = ble_adv::addrTypeName(ble_adv::addrType(d.addr, d.random));
  o["rssi"] = d.rssi;
  o["best"] = d.best;
  o["first"] = d.first;
  o["last"] = d.last;
  o["n"] = d.adverts;
  o["conn"] = d.connectable;
  const ble_adv::Info& i = d.info;
  if (i.name[0]) o["name"] = i.name;
  o["kind"] = ble_adv::kindName(i.kind);
  o["label"] = ble_adv::kindLabel(i.kind);
  if (i.tracker != ble_adv::TrackerState::NotTracker) {
    o["tracker"] = ble_adv::trackerName(i.tracker);
    o["with_s"] = (d.last - d.streakStart) / 1000;
  }
  if (i.kind == ble_adv::Kind::DultTracker) o["net"] = i.dultNetwork;
  if (d.maker[0]) o["maker"] = d.maker;
  if (i.hasMfr) {
    o["company"] = i.company;
    if (const char* c = ble_adv::companyName(i.company)) o["company_name"] = c;
    char hex[ble_adv::kMfrMax * 2 + 1];
    for (uint8_t k = 0; k < i.mfrLen; ++k) snprintf(hex + k * 2, 3, "%02x", i.mfr[k]);
    hex[i.mfrLen * 2] = '\0';
    o["mfr"] = hex;
    o["mfr_len"] = i.mfrTotal;
  }
  if (i.uuidCount) {
    JsonArray u = o["uuids"].to<JsonArray>();
    for (uint8_t k = 0; k < i.uuidCount; ++k) {
      char s[5];
      snprintf(s, sizeof(s), "%04x", i.uuids[k]);
      u.add(s);
    }
  }
  if (i.txPower != ble_adv::kNoTxPower) o["tx"] = i.txPower;
  if (i.appearance) o["app"] = i.appearance;
  if (i.hasFlags) o["flags"] = i.flags;
}

void fillStatus(JsonObject o) {
  size_t n = 0, trackers = 0, separated = 0;
  for (const Device& d : devices) {
    if (!d.used) continue;
    n++;
    if (ble_adv::isTracker(d.info.kind)) trackers++;
    if (d.info.tracker == ble_adv::TrackerState::Separated) separated++;
  }
  o["running"] = isRunning;
  o["demo"] = demo::enabled();
  o["passive"] = true;
  o["devices"] = n;
  o["max"] = kMaxDevices;
  o["trackers"] = trackers;
  o["separated"] = separated;
  o["adverts"] = advertCount;
  o["drops"] = drops;
  o["follow_min"] = followMs() / 60000;
  o["seconds"] = isRunning ? (millis() - startedMs) / 1000 : 0;
}

void emitState() { bus::emit("ble.state", fillStatus); }

const char* start() {
  if (isRunning) return nullptr;
  if (!demo::enabled()) {
    isRunning = true;  // before the scan starts: the callback checks it
    const char* err = bringUp();
    if (!err) err = scanStart();
    if (err) {
      isRunning = false;
      bringDown();
      LOGE("ble", "start failed: %s", err);
      return err;
    }
    LOGI("ble", "passive BLE scan started (listening only, nothing sent)");
  } else {
    isRunning = true;
    LOGI("ble", "demo BLE scan started (made-up devices, radio off)");
  }
  startedMs = millis();
  emitState();
  return nullptr;
}

void stopScan() {
  if (!isRunning) return;
  isRunning = false;
  bringDown();
  if (queue) xQueueReset(queue);
  LOGI("ble", "BLE scan stopped");
  emitState();
}

// Sent in pages of up to 16 devices: the whole list in one message would
// need ~40 KB of RAM at once, about all that's left with Bluetooth on.
// The phone asks again with {from: next} until there is no "next".
constexpr size_t kPage = 16;

const char* listCmd(JsonVariantConst params, JsonObject out) {
  const uint32_t since = params["since"] | 0u;
  const size_t from = params["from"] | 0u;
  out["now"] = millis();
  out["evicted"] = evicted;
  JsonArray arr = out["devices"].to<JsonArray>();
  size_t added = 0;
  for (size_t i = from; i < kMaxDevices; ++i) {
    const Device& d = devices[i];
    if (!d.used || (since != 0 && d.last <= since)) continue;
    if (added == kPage) {
      out["next"] = i;
      break;
    }
    fillDevice(d, arr.add<JsonObject>());
    added++;
  }
  return nullptr;
}

}  // namespace

void begin() {
  // The ESP32 sets aside RAM for Classic Bluetooth too. DeadPixel only uses
  // BLE, so hand that back to the heap now (it can only happen before the
  // controller first starts, and can't be undone until reboot).
  const uint32_t before = ESP.getFreeHeap();
  esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
  LOGI("ble", "Classic Bluetooth RAM handed back: %u KB", static_cast<unsigned>((ESP.getFreeHeap() - before) / 1024));
  queue = xQueueCreate(kQueueLen, sizeof(Adv));
  bus::registerCommand("ble.start", "Passive BLE scan: listen for advertisements", [](JsonVariantConst, JsonObject out) -> const char* {
    if (const char* why = radio::request(radio::User::Bluetooth)) return why;
    const char* paused = radio::makeRoom(radio::User::Bluetooth);
    if (const char* err = start()) return err;
    fillStatus(out);
    if (paused) out["paused"] = paused;
    return nullptr;
  });
  bus::registerCommand("ble.stop", "Stop the BLE scan", [](JsonVariantConst, JsonObject out) -> const char* {
    stopScan();
    fillStatus(out);
    return nullptr;
  });
  bus::registerCommand("ble.status", "BLE scan state", [](JsonVariantConst, JsonObject out) -> const char* {
    fillStatus(out);
    return nullptr;
  });
  bus::registerCommand("ble.list", "BLE devices heard {since=0, from=0} (16 per page, then {from: next})", listCmd);
  bus::registerCommand("ble.clear", "Forget all BLE devices heard", [](JsonVariantConst, JsonObject out) -> const char* {
    clear();
    LOGI("ble", "BLE device list cleared");
    fillStatus(out);
    return nullptr;
  });
}

void update() {
  const uint32_t now = millis();
  if (isRunning && demo::enabled() && now - lastDemoMs >= kDemoTickMs) {
    lastDemoMs = now;
    demo_ble::tick();
  }
  if (queue) {
    Adv a;
    for (int i = 0; i < 32 && xQueueReceive(queue, &a, 0) == pdTRUE; ++i) {
      if (isRunning) handle(a);
    }
  }
  if (now - lastCheckMs >= kCheckMs) {
    lastCheckMs = now;
    if (isRunning) checkTrackers(now);
  }
}

bool running() { return isRunning; }

size_t deviceCount() {
  size_t n = 0;
  for (const Device& d : devices) if (d.used) n++;
  return n;
}

void stop() { stopScan(); }

void clear() {
  memset(devices, 0, sizeof(devices));
  evicted++;  // tells phones to fetch the whole list again
}

void demoSwitched() {
  // A real scan must not carry on in demo mode, and made-up devices must
  // not linger after it. The phone reloads on the switch anyway.
  if (isRunning) {
    isRunning = false;
    bringDown();
  }
  if (queue) xQueueReset(queue);
  demo_ble::reset();
  clear();
  advertCount = 0;
  drops = 0;
  emitState();
}

void inject(const uint8_t addr[6], bool random, bool connectable, int8_t rssi, const uint8_t* data,
            size_t len) {
  if (!isRunning || !demo::enabled()) return;
  Adv a;
  memcpy(a.addr, addr, 6);
  a.random = random;
  a.connectable = connectable;
  a.rssi = rssi;
  a.len = len > sizeof(a.data) ? sizeof(a.data) : len;
  memcpy(a.data, data, a.len);
  handle(a);
}

void forEachDevice(void (*fn)(const uint8_t addr[6], int8_t rssi)) {
  for (const Device& d : devices) {
    if (d.used) fn(d.addr, d.rssi);
  }
}

void histCollect(const std::function<void(hist::Rec&, uint16_t& slot)>& fn) {
  hist::Rec r;
  for (Device& d : devices) {
    if (!d.used) continue;
    memset(&r, 0, sizeof(r));
    r.kind = hist::kBle;
    if (d.random) r.flags |= hist::kFlagRandom;
    memcpy(r.mac, d.addr, 6);
    r.first = d.first;
    r.last = d.last;
    r.rssi = d.best;
    r.sec = static_cast<uint8_t>(d.info.kind);
    r.extra = static_cast<uint8_t>(d.info.tracker);
    r.count = hist::clip16(d.adverts);
    hist::setName(r, d.info.name);
    fn(r, d.hist);
  }
}

bool findDevice(const uint8_t addr[6], Seen& out) {
  for (const Device& d : devices) {
    if (!d.used || memcmp(d.addr, addr, 6) != 0) continue;
    memcpy(out.addr, d.addr, 6);
    out.random = d.random;
    out.rssi = d.rssi;
    out.first = d.first;
    out.last = d.last;
    out.withYouMs = d.last - d.streakStart;
    out.kind = d.info.kind;
    out.tracker = d.info.tracker;
    out.name = d.info.name;
    out.maker = d.maker;
    const char* c = d.info.hasMfr ? ble_adv::companyName(d.info.company) : nullptr;
    out.company = c ? c : "";
    return true;
  }
  return false;
}

}  // namespace ble
