// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// wifi_view.cpp: the CYD's WiFi tab. Two views:
//
//   List     networks heard by the sniffer, strongest first, 5 rows at a
//            time. Drag to scroll, or use the arrows. Open networks get an
//            orange tag. Tap a row for its details.
//   Details  one network's facts in plain words plus one teaching line,
//            with HUNT IT and TRUST buttons (the phone's hunt.* / trust.*
//            commands, so the radio rules and refusals are the same).
//
// Data comes straight from the device table (devices::forEachAp), not JSON.
// The list keeps only {BSSID, signal} per network (64 x 7 bytes) and
// redraws a row only when what it shows has changed (a hash per row).

#include <Arduino.h>

#include "core/recon/devices.h"
#include "core/recon/hunt.h"
#include "core/recon/sniffer.h"
#include "core/trusted.h"
#include "frontend/screen/ui.h"

namespace screen {
namespace wifi_view {
namespace {

// --- Layout ----------------------------------------------------------------------

// List layout and kListMs: ui.h.
constexpr uint32_t kDetailMs = 1000;  // live signal on the details view

// --- State -------------------------------------------------------------------------

struct Row {
  uint8_t bssid[6];
  int8_t rssi;
};
Row rows[devices::kMaxAps];
uint8_t count = 0;
uint8_t top = 0;                // first row shown
uint32_t rowHash[kMaxRows] = {};   // what each visible slot shows now
uint16_t shownCount = 0xFFFF;   // header
bool emptySniffing = false;     // which empty-list message is showing

bool detail = false;
uint8_t detailBssid[6];
uint32_t lastMs = 0;
uint32_t detailHash = 0;

uint32_t fnv(uint32_t h, const void* data, size_t n) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}

// Strongest first. Signals are compared in 5 dB steps so rows don't swap
// places on every small wobble; ties keep a fixed order (by BSSID).
bool before(const Row& a, const Row& b) {
  const int sa = a.rssi / 5, sb = b.rssi / 5;
  if (sa != sb) return sa > sb;
  return memcmp(a.bssid, b.bssid, 6) < 0;
}

void snapshot() {
  count = 0;
  devices::forEachAp([](const devices::Ap& a) {
    if (count >= devices::kMaxAps) return;
    memcpy(rows[count].bssid, a.bssid, 6);
    rows[count].rssi = a.rssi;
    count++;
  });
  for (uint8_t i = 1; i < count; ++i) {  // insertion sort: 64 at most
    Row r = rows[i];
    int j = i - 1;
    while (j >= 0 && before(r, rows[j])) {
      rows[j + 1] = rows[j];
      --j;
    }
    rows[j + 1] = r;
  }
  if (count <= kRows) top = 0;
  else if (top > count - kRows) top = count - kRows;
}

// --- Words for security ---------------------------------------------------------------

const char* secLabel(uint8_t sec) {
  using namespace devices;
  if (!sec) return "OPEN";
  if (sec & kSecWep) return "WEP";
  if (sec & kSecEnterprise) return "ENTERPRISE";
  if ((sec & kSecWpa3) && (sec & kSecWpa2)) return "WPA2/3";
  if (sec & kSecWpa3) return "WPA3";
  if (sec & kSecWpa2) return "WPA2";
  if (sec & kSecWpa) return "WPA";
  if (sec & kSecOwe) return "OWE";
  return "?";
}

// Weak or no protection: drawn orange ("pay attention").
bool secWeak(uint8_t sec) {
  using namespace devices;
  if (!sec) return true;
  if (sec & (kSecWpa2 | kSecWpa3 | kSecEnterprise | kSecOwe)) return false;
  return true;  // WEP or WPA (TKIP) only
}

// One teaching line, two short rows of font 1 (52 characters each).
void teaching(uint8_t sec, const char*& a, const char*& b) {
  using namespace devices;
  if (!sec) { a = "No password: anyone nearby can read traffic"; b = "that isn't protected by HTTPS."; return; }
  if (sec & kSecWep) { a = "WEP is broken: it can be cracked in minutes."; b = "Avoid it, or upgrade the router."; return; }
  if (sec & kSecEnterprise) { a = "Enterprise: each person signs in with their"; b = "own account, as at work or school."; return; }
  if (sec & kSecWpa3) { a = "WPA3 is the newest, strongest home WiFi"; b = "protection."; return; }
  if (sec & kSecWpa2) { a = "WPA2 is fine with a long, unique password."; b = ""; return; }
  if (sec & kSecWpa) { a = "Old WPA (TKIP) is weak. WPA2 or WPA3 is"; b = "much safer."; return; }
  a = "Enhanced Open: no password, but traffic to"; b = "the router is still encrypted.";
}

// --- List --------------------------------------------------------------------------------

void drawHeader() {
  char buf[32];
  if (count > kRows) {
    snprintf(buf, sizeof(buf), "%u NETWORKS  %u-%u", count, top + 1, top + kRows);
  } else {
    snprintf(buf, sizeof(buf), count == 1 ? "1 NETWORK" : "%u NETWORKS", count);
  }
  listHeader(buf, top, count);
}

uint32_t hashOf(const devices::Ap& a) {
  uint32_t h = 2166136261u;
  h = fnv(h, a.bssid, 6);
  const uint8_t bars = barsOf(a.rssi);
  h = fnv(h, &bars, 1);
  h = fnv(h, &a.sec, 1);
  h = fnv(h, &a.channel, 1);
  h = fnv(h, a.ssid, strlen(a.ssid));
  const uint16_t clients = devices::clientsOf(a.bssid);
  h = fnv(h, &clients, 2);
  const bool trusted = trusted::hasBssid(a.bssid);
  return fnv(h, &trusted, 1);
}

void drawRow(uint8_t slot, const devices::Ap* a) {
  const int16_t y = rowClear(slot);
  if (!a) return;

  signalBars(10, y + 22, a->rssi);

  const char* tag = secLabel(a->sec);
  const int16_t tagX = pill(kW - 10, y + 9, tag, secWeak(a->sec) ? kOrange : (a->sec & devices::kSecWpa3 ? kCyan : kDim), secWeak(a->sec), kBg);

  char name[40];
  if (a->ssid[0]) {
    fitText(name, sizeof(name), a->ssid, tagX - 36, 2);
    tft.setTextColor(kText, kBg);
  } else {
    snprintf(name, sizeof(name), "(hidden name)");
    tft.setTextColor(kDim, kBg);
  }
  tft.setTextDatum(TL_DATUM);
  tft.drawString(name, 30, y + 2, 2);

  char sub[64];
  const uint16_t clients = devices::clientsOf(a->bssid);
  char maker[20];
  fitText(maker, sizeof(maker), a->vendor[0] ? a->vendor : "", 110, 1);
  snprintf(sub, sizeof(sub), "ch %u  %u device%s%s%s%s", a->channel, clients, clients == 1 ? "" : "s",
           maker[0] ? "  " : "", maker, trusted::hasBssid(a->bssid) ? "  TRUSTED" : "");
  tft.setTextColor(kDim, kBg);
  tft.drawString(sub, 30, y + 20, 1);
}

void drawEmpty() {
  emptySniffing = sniffer::running();
  tft.fillRect(0, kRowY, kW, kTabY - kRowY, kBg);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(kText, kBg);
  tft.drawString("No networks yet.", 12, kRowY + 16, 2);
  tft.setTextColor(kDim, kBg);
  if (sniffer::running()) {
    tft.drawString("Listening... they appear here as", 12, kRowY + 40, 2);
    tft.drawString("their beacons are heard.", 12, kRowY + 58, 2);
  } else {
    tft.drawString("DeadPixel isn't listening right now.", 12, kRowY + 40, 2);
    button(12, kRowY + 76, 140, 36, "START LISTENING", false);
  }
}

void drawList(bool all) {
  if (all) {
    for (uint8_t i = 0; i < kRows; ++i) rowHash[i] = 0;
    shownCount = 0xFFFF;
  }
  if (count != shownCount || all) {
    drawHeader();
    if (count == 0) drawEmpty();
    else if (shownCount == 0 || shownCount == 0xFFFF) tft.fillRect(0, kRowY, kW, kTabY - kRowY, kBg);
    shownCount = count;
  }
  if (count == 0) return;
  for (uint8_t i = 0; i < kRows; ++i) {
    const uint8_t idx = top + i;
    const devices::Ap* a = idx < count ? devices::findAccessPoint(rows[idx].bssid) : nullptr;
    const uint32_t h = a ? hashOf(*a) : 1;
    if (h != rowHash[i]) {
      drawRow(i, a);
      rowHash[i] = h;
    }
  }
}

// --- Details -----------------------------------------------------------------------------

constexpr int16_t kTeachY = kKvY + 6 * kKvH + 2;
#define kActY (kTabY - 36)  // these follow the screen shape
#define kActW ((kW - 24) / 2)
constexpr int16_t kActH = 32;

bool huntingThis() {
  uint8_t m[6];
  return hunt::targetMac(m) && memcmp(m, detailBssid, 6) == 0;
}

void detailButtons() {
  const bool trustedNow = trusted::hasBssid(detailBssid);
  button(8, kActY, kActW, kActH, huntingThis() ? "STOP HUNT" : "HUNT IT", huntingThis());
  button(kW - 8 - kActW, kActY, kActW, kActH, trustedNow ? "TRUSTED" : "MARK TRUSTED", trustedNow);
}

// The live parts: signal, devices, last heard, buttons.
void detailLive(const devices::Ap& a) {
  char buf[40];
  static const char* const kWords[5] = {"very weak", "weak", "fair", "good", "strong"};
  snprintf(buf, sizeof(buf), "     %d dBm, %s", a.rssi, kWords[barsOf(a.rssi)]);
  kv(0, "Signal", buf, kText);
  signalBars(kValX, kKvY + 13, a.rssi);
  snprintf(buf, sizeof(buf), "%u", devices::clientsOf(a.bssid));
  kv(4, "Devices on it", buf, kText);
  detailButtons();
}

uint32_t detailHashOf(const devices::Ap& a) {
  uint32_t h = 2166136261u;
  h = fnv(h, &a.rssi, 1);
  const uint16_t c = devices::clientsOf(a.bssid);
  h = fnv(h, &c, 2);
  const bool t = trusted::hasBssid(a.bssid), hu = huntingThis();
  h = fnv(h, &t, 1);
  return fnv(h, &hu, 1);
}

void drawDetail() {
  const devices::Ap* a = devices::findAccessPoint(detailBssid);
  if (!a) detailTop(nullptr, kText);
  else if (a->ssid[0]) detailTop(a->ssid, kText);
  else detailTop("(hidden name)", kDim);
  if (!a) {
    tft.setTextColor(kText, kBg);
    tft.drawString("This network dropped off the list.", 12, kKvY + 8, 2);
    tft.setTextColor(kDim, kBg);
    tft.drawString("The list keeps the 64 heard most recently.", 12, kKvY + 30, 1);
    detailHash = 0;
    return;
  }

  char buf[40];
  snprintf(buf, sizeof(buf), "%s%s", a->sec ? secLabel(a->sec) : "Open, no password",
           (a->sec && secWeak(a->sec)) ? " (weak)" : "");
  kv(1, "Security", buf, secWeak(a->sec) ? kOrange : kText);
  snprintf(buf, sizeof(buf), "%u", a->channel);
  kv(2, "Channel", buf, kText);
  fitText(buf, sizeof(buf), a->vendor[0] ? a->vendor : "unknown", kW - kValX - 8, 2);
  kv(3, "Made by", buf, a->vendor[0] ? kText : kDim);
  char age[16];
  ageText(millis() - a->firstMs, age, sizeof(age));
  kv(5, "First heard", age, kText);

  const char *l1, *l2;
  teaching(a->sec, l1, l2);
  tft.setTextColor(kDim, kBg);
  tft.drawString(l1, 12, kTeachY, 1);
  tft.drawString(l2, 12, kTeachY + 10, 1);

  detailLive(*a);
  detailHash = detailHashOf(*a);
}

void command(const char* name, const char* key) {
  char mac[18], json[96];
  macText(detailBssid, mac);
  snprintf(json, sizeof(json), R"({"id":20,"command":"%s","params":{"%s":"%s"}})", name, key, mac);
  send(json);
}

}  // namespace

void open() {
  detail = false;
  top = 0;
}

void draw() {
  lastMs = millis();
  if (detail) {
    drawDetail();
    return;
  }
  tft.fillRect(0, kBarH, kW, kTabY - kBarH, kBg);
  snapshot();
  drawList(true);
}

void refresh(uint32_t now, bool touching) {
  if (detail) {
    if (now - lastMs < kDetailMs) return;
    lastMs = now;
    const devices::Ap* a = devices::findAccessPoint(detailBssid);
    if (!a) {
      if (detailHash) drawDetail();  // it just dropped off
      return;
    }
    if (!detailHash) {               // it came back
      drawDetail();
      return;
    }
    const uint32_t h = detailHashOf(*a);
    if (h != detailHash) {
      detailLive(*a);
      detailHash = h;
    }
    return;
  }
  if (touching || now - lastMs < kListMs) return;  // never reshuffle under a finger
  lastMs = now;
  const uint8_t was = count;
  snapshot();
  if ((was == 0) != (count == 0) || (count == 0 && sniffer::running() != emptySniffing)) {
    drawList(true);
    return;
  }
  drawList(false);
}

// The row for top + slot (slot may be kRows: the partial row while
// dragging), and remember what the slot shows.
void paintSlot(uint8_t i) {
  const uint8_t idx = top + i;
  const devices::Ap* a = idx < count ? devices::findAccessPoint(rows[idx].bssid) : nullptr;
  drawRow(i, a);
  if (i < kRows) rowHash[i] = a ? hashOf(*a) : 1;
}

uint8_t frac = 0;  // pixels past `top` while dragging

void drag(int dy) {
  if (detail) return;
  const uint8_t was = top;
  if (!dragList(top, frac, dy, count)) return;
  if (!smoothRows(paintSlot, frac)) {  // no RAM for the row buffer: whole rows
    frac = 0;
    drawHeader();
    drawList(false);
    return;
  }
  if (top != was) drawHeader();
  else scrollBar(top, count);
}

void settle() {
  if (detail) return;
  if (frac) settleList(top, frac, count, paintSlot);
  smoothDone();
  drawHeader();
}

void scroll(int n) {
  if (detail) return;
  const uint8_t t = scrolled(top, n, count);
  if (t == top) return;
  top = t;
  drawHeader();
  drawList(false);
}

bool tap(int16_t x, int16_t y) {
  if (detail) {
    if (tapBack(x, y)) {
      detail = false;
      draw();
      return true;
    }
    if (y >= kActY && y < kActY + kActH && devices::findAccessPoint(detailBssid)) {
      if (x < kW / 2) {
        if (huntingThis()) send(R"({"id":21,"command":"hunt.stop"})");
        else command("hunt.start", "mac");
      } else {
        command(trusted::hasBssid(detailBssid) ? "trust.remove" : "trust.add", "bssid");
      }
      lastMs = 0;  // show the new state on the next refresh
      return true;
    }
    return false;
  }

  if (y >= kHeadY && y < kHeadY + kHeadH) {
    if (x >= kUpX && x < kUpX + kArrowW) scroll(-static_cast<int>(kRows));
    else if (x >= kDownX) scroll(kRows);
    return true;
  }
  if (count == 0) {
    if (!sniffer::running() && y >= kRowY + 76 && y < kRowY + 112 && x < 160) {
      send(R"({"id":22,"command":"sniff.start","params":{"mode":"sweep"}})");
      return true;
    }
    return false;
  }
  if (y >= kRowY && y < kRowY + kRows * kRowH) {
    const uint8_t idx = top + (y - kRowY) / kRowH;
    if (idx >= count) return false;
    memcpy(detailBssid, rows[idx].bssid, 6);
    detail = true;
    draw();
    return true;
  }
  return false;
}

}  // namespace wifi_view
}  // namespace screen
