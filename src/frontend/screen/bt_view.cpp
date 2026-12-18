// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// bt_view.cpp: the CYD's Bluetooth tab. Same shape as the WiFi tab:
//
//   List     Bluetooth devices heard by the passive scan. Trackers away from
//            their owner come first (orange TRACKER tag), then the rest,
//            strongest first. SCAN / STOP in the header runs ble.start /
//            ble.stop (one radio mode at a time, like the phone).
//   Details  what kind of device it is, who made it, how long it has been
//            around, and one line on what that means.
//
// Reads the scanner's table directly (ble::forEachDevice / findDevice). The
// list keeps {address, signal, tracker} per device (64 x 8 bytes).

#include <Arduino.h>

#include "core/recon/ble_adv.h"
#include "core/recon/ble_scanner.h"
#include "frontend/screen/ui.h"
#include "hal/board.h"

namespace screen {
namespace bt_view {
namespace {

constexpr uint32_t kDetailMs = 1000;
// SCAN / STOP button in the list header, between the title and the arrows.
#define kScanW (portrait() ? 60 : 76)  // depends on the screen shape
#define kScanX (kUpX - kScanW - 4)

struct Row {
  uint8_t addr[6];
  int8_t rssi;
  bool away;  // a tracker separated from its owner
};
Row rows[board::kMaxBle];
uint8_t count = 0;
uint8_t top = 0;
uint32_t rowHash[kMaxRows] = {};
uint16_t shownCount = 0xFFFF;
bool shownRunning = false;

bool detail = false;
uint8_t detailAddr[6];
uint32_t lastMs = 0;
uint32_t detailHash = 0;

uint32_t fnv(uint32_t h, const void* data, size_t n) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}

bool isTracker(const ble::Seen& s) { return ble_adv::isTracker(s.kind); }
bool isAway(const ble::Seen& s) { return s.tracker == ble_adv::TrackerState::Separated; }

// Trackers away from their owner first, then strongest (5 dB steps), then
// by address so equal rows keep their places.
bool before(const Row& a, const Row& b) {
  if (a.away != b.away) return a.away;
  const int sa = a.rssi / 5, sb = b.rssi / 5;
  if (sa != sb) return sa > sb;
  return memcmp(a.addr, b.addr, 6) < 0;
}

void snapshot() {
  count = 0;
  ble::forEachDevice([](const uint8_t addr[6], int8_t rssi) {
    if (count >= board::kMaxBle) return;
    Row& r = rows[count++];
    memcpy(r.addr, addr, 6);
    r.rssi = rssi;
    ble::Seen s;
    r.away = ble::findDevice(addr, s) && isAway(s);
  });
  for (uint8_t i = 1; i < count; ++i) {
    Row r = rows[i];
    int j = i - 1;
    while (j >= 0 && before(r, rows[j])) {
      rows[j + 1] = rows[j];
      --j;
    }
    rows[j + 1] = r;
  }
  top = scrolled(top, 0, count);
}

// What to call it: its own name, else what kind of device, else the maker.
const char* titleOf(const ble::Seen& s) {
  if (s.name[0]) return s.name;
  if (s.kind != ble_adv::Kind::Unknown) return ble_adv::kindLabel(s.kind);
  if (s.maker[0]) return s.maker;
  if (s.company[0]) return s.company;
  return "Unknown device";
}

const char* makerOf(const ble::Seen& s) { return s.maker[0] ? s.maker : s.company; }

// One teaching line (two rows of font 1).
void teaching(const ble::Seen& s, const char*& a, const char*& b) {
  using ble_adv::Kind;
  using ble_adv::TrackerState;
  if (isTracker(s)) {
    if (s.tracker == TrackerState::Separated) {
      a = "Away from its owner. If it keeps turning up";
      b = "wherever you go, check your bags and car.";
    } else if (s.tracker == TrackerState::NearOwner) {
      a = "Its owner's phone is close by, which is";
      b = "normal: someone nearby has a tracker.";
    } else {
      a = "A location tracker. This kind doesn't say";
      b = "whether its owner is near.";
    }
    return;
  }
  switch (s.kind) {
    case Kind::AppleDevice:
      a = "Apple devices change their address every";
      b = "few minutes, so one can show up twice.";
      return;
    case Kind::IBeacon:
    case Kind::Eddystone:
      a = "A beacon: shops and apps use these to tell";
      b = "where your phone is indoors.";
      return;
    case Kind::FastPair:
    case Kind::MicrosoftDevice:
      a = "Headphones, speakers or a PC saying it is";
      b = "ready to pair. Nothing is paired here.";
      return;
    default:
      a = "DeadPixel only listens: it never connects to";
      b = "or pairs with Bluetooth devices.";
  }
}

// --- List --------------------------------------------------------------------------------

void drawHeader() {
  char buf[24];
  snprintf(buf, sizeof(buf), count == 1 ? "1 DEVICE" : "%u DEVICES", count);
  listHeader(buf, top, count);
  shownRunning = ble::running();
  button(kScanX, kHeadY + 2, kScanW, kHeadH - 4, shownRunning ? "STOP" : "SCAN", shownRunning);
}

uint32_t hashOf(const ble::Seen& s) {
  uint32_t h = 2166136261u;
  h = fnv(h, s.addr, 6);
  const uint8_t bars = barsOf(s.rssi);
  h = fnv(h, &bars, 1);
  h = fnv(h, &s.kind, 1);
  h = fnv(h, &s.tracker, 1);
  h = fnv(h, s.name, strlen(s.name));
  const uint32_t mins = s.withYouMs / 60000;  // the "with you" minutes
  return fnv(h, &mins, 4);
}

void drawRow(uint8_t slot, const ble::Seen* s) {
  const int16_t y = rowClear(slot);
  if (!s) return;
  signalBars(10, y + 22, s->rssi);

  int16_t right = kW - 10;
  if (isTracker(*s)) right = pill(right, y + 9, "TRACKER", isAway(*s) ? kOrange : kDim, isAway(*s), kBg) - 4;

  char name[40];
  fitText(name, sizeof(name), titleOf(*s), right - 34, 2);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(s->name[0] || s->kind != ble_adv::Kind::Unknown ? kText : kDim, kBg);
  tft.drawString(name, 30, y + 2, 2);

  // Under the name: what kind (if the name is its own), maker, and how
  // long a tracker has been around.
  char maker[24], sub[64];
  fitText(maker, sizeof(maker), makerOf(*s), 120, 1);
  const char* kind = (s->name[0] && s->kind != ble_adv::Kind::Unknown) ? ble_adv::kindLabel(s->kind) : "";
  char with[24] = "";
  if (isTracker(*s)) {
    char age[12];
    ageText(s->withYouMs, age, sizeof(age), false);
    snprintf(with, sizeof(with), "with you %s", age);
  }
  snprintf(sub, sizeof(sub), "%s%s%s%s%s", kind, kind[0] && maker[0] ? "  " : "", maker,
           (kind[0] || maker[0]) && with[0] ? "  " : "", with);
  if (!sub[0]) snprintf(sub, sizeof(sub), "%s", s->random ? "private address" : "fixed address");
  tft.setTextColor(kDim, kBg);
  tft.drawString(sub, 30, y + 20, 1);
}

void drawEmpty() {
  tft.fillRect(0, kRowY, kW, kTabY - kRowY, kBg);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(kText, kBg);
  tft.drawString("No Bluetooth devices yet.", 12, kRowY + 16, 2);
  tft.setTextColor(kDim, kBg);
  if (ble::running()) {
    tft.drawString("Listening... phones, watches, earbuds", 12, kRowY + 40, 2);
    tft.drawString("and trackers appear here.", 12, kRowY + 58, 2);
  } else {
    tft.drawString("Tap SCAN to listen. WiFi listening", 12, kRowY + 40, 2);
    tft.drawString("pauses: one radio mode at a time.", 12, kRowY + 58, 2);
  }
}

void drawList(bool all) {
  if (all) {
    for (uint8_t i = 0; i < kRows; ++i) rowHash[i] = 0;
    shownCount = 0xFFFF;
  }
  if (count != shownCount || ble::running() != shownRunning) {
    const bool wasEmpty = shownCount == 0;
    drawHeader();
    if (count == 0) drawEmpty();
    else if (wasEmpty || shownCount == 0xFFFF) tft.fillRect(0, kRowY, kW, kTabY - kRowY, kBg);
    if (count != 0 && wasEmpty) {
      for (uint8_t i = 0; i < kRows; ++i) rowHash[i] = 0;
    }
    shownCount = count;
  }
  if (count == 0) return;
  for (uint8_t i = 0; i < kRows; ++i) {
    const uint8_t idx = top + i;
    ble::Seen s;
    const bool have = idx < count && ble::findDevice(rows[idx].addr, s);
    const uint32_t h = have ? hashOf(s) : 1;
    if (h != rowHash[i]) {
      drawRow(i, have ? &s : nullptr);
      rowHash[i] = h;
    }
  }
}

// --- Details -----------------------------------------------------------------------------

constexpr int16_t kTeachY = kKvY + 6 * kKvH + 4;

void detailLive(const ble::Seen& s) {
  static const char* const kWords[5] = {"very weak", "weak", "fair", "good", "strong"};
  char buf[40];
  snprintf(buf, sizeof(buf), "     %d dBm, %s", s.rssi, kWords[barsOf(s.rssi)]);
  kv(0, "Signal", buf, kText);
  signalBars(kValX, kKvY + 13, s.rssi);
  char age[16];
  if (isTracker(s)) {
    ageText(s.withYouMs, age, sizeof(age), false);
    kv(5, "With you for", age, isAway(s) ? kOrange : kText);
  } else {
    ageText(millis() - s.last, age, sizeof(age));
    kv(5, "Last heard", age, kText);
  }
}

uint32_t detailHashOf(const ble::Seen& s) {
  uint32_t h = 2166136261u;
  h = fnv(h, &s.rssi, 1);
  h = fnv(h, &s.tracker, 1);
  const uint32_t secs = (isTracker(s) ? s.withYouMs : millis() - s.last) / 1000;
  return fnv(h, &secs, 4);
}

void drawDetail() {
  ble::Seen s;
  if (!ble::findDevice(detailAddr, s)) {
    detailTop(nullptr, kText);
    tft.setTextColor(kText, kBg);
    tft.drawString("This device dropped off the list.", 12, kKvY + 8, 2);
    tft.setTextColor(kDim, kBg);
    tft.drawString("The list keeps the 64 heard most recently.", 12, kKvY + 30, 1);
    detailHash = 0;
    return;
  }
  detailTop(titleOf(s), kText);

  char buf[40];
  const char* kind = ble_adv::kindLabel(s.kind);
  if (isTracker(s) && isAway(s)) snprintf(buf, sizeof(buf), "%s", "Tracker, away from owner");
  else fitText(buf, sizeof(buf), kind, kW - kValX - 8, 2);
  kv(1, "Type", buf, isAway(s) ? kOrange : kText);
  fitText(buf, sizeof(buf), makerOf(s)[0] ? makerOf(s) : "unknown", kW - kValX - 8, 2);
  kv(2, "Made by", buf, makerOf(s)[0] ? kText : kDim);
  kv(3, "Address", s.random ? "private (changes)" : "fixed", kText);
  char age[16];
  ageText(millis() - s.first, age, sizeof(age));
  kv(4, "First heard", age, kText);

  const char *l1, *l2;
  teaching(s, l1, l2);
  tft.setTextColor(kDim, kBg);
  tft.drawString(l1, 12, kTeachY, 1);
  tft.drawString(l2, 12, kTeachY + 10, 1);

  detailLive(s);
  detailHash = detailHashOf(s);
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
    ble::Seen s;
    if (!ble::findDevice(detailAddr, s)) {
      if (detailHash) drawDetail();  // it just dropped off
      return;
    }
    if (!detailHash) {
      drawDetail();
      return;
    }
    const uint32_t h = detailHashOf(s);
    if (h != detailHash) {
      detailLive(s);
      detailHash = h;
    }
    return;
  }
  // The SCAN / STOP button follows the radio straight away.
  if (ble::running() != shownRunning) {
    snapshot();
    drawList(count == 0 || shownCount == 0);
    return;
  }
  if (touching || now - lastMs < kListMs) return;
  lastMs = now;
  const uint8_t was = count;
  snapshot();
  drawList((was == 0) != (count == 0));
}

// The row for top + slot (slot may be kRows: the partial row while
// dragging), and remember what the slot shows.
void paintSlot(uint8_t i) {
  const uint8_t idx = top + i;
  ble::Seen s;
  const bool have = idx < count && ble::findDevice(rows[idx].addr, s);
  drawRow(i, have ? &s : nullptr);
  if (i < kRows) rowHash[i] = have ? hashOf(s) : 1;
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
    return false;
  }
  if (y >= kHeadY && y < kHeadY + kHeadH && x >= kScanX && x < kScanX + kScanW) {
    send(ble::running() ? R"({"id":30,"command":"ble.stop"})" : R"({"id":31,"command":"ble.start"})");
    return true;
  }
  if (const int8_t dir = headerArrow(x, y)) {
    scroll(dir * kRows);
    return true;
  }
  const int8_t slot = rowAt(y);
  if (slot < 0 || count == 0 || top + slot >= count) return false;
  memcpy(detailAddr, rows[top + slot].addr, 6);
  detail = true;
  draw();
  return true;
}

}  // namespace bt_view
}  // namespace screen
