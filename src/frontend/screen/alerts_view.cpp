// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// alerts_view.cpp: the CYD's Alerts tab.
//
//   List     what the detectors spotted, newest first: a colour strip for how
//            serious it is, the title, the network and when. MONITOR in the
//            header arms or disarms monitor mode (monitor.start / .stop).
//            Opening the tab marks every alert read (monitor.ack), the same
//            as opening alerts on the phone; new ones keep a dot until you
//            leave the tab.
//   Details  the alert's facts, its one-line note, what to do, and DISMISS
//            (monitor.dismiss).
//
// Reads the alert list directly (monitor::shownAt / findAlert): at most 20.

#include <Arduino.h>

#include "core/recon/monitor.h"
#include "frontend/screen/ui.h"
#include "hal/board.h"

namespace screen {
namespace alerts_view {
namespace {

constexpr uint32_t kDetailMs = 1000;
// Sizes that depend on the screen's shape (see setLayout()).
#define kMonW (portrait() ? 76 : 96)  // MONITOR button in the header
#define kMonX (kUpX - kMonW - 4)
#define kActY (kTabY - 32)
#define kActW ((kW - 24) / 2)
constexpr int16_t kActH = 28;

uint16_t ids[board::kMaxAlerts];  // newest first
bool fresh[board::kMaxAlerts];    // unread when the tab was opened
uint8_t count = 0;
uint8_t top = 0;
uint32_t rowHash[kMaxRows] = {};
uint16_t shownCount = 0xFFFF;
bool shownArmed = false;

// Alerts that were unread when the tab opened (they keep a dot).
uint16_t freshIds[board::kMaxAlerts];
uint8_t freshCount = 0;

bool detail = false;
uint16_t detailId = 0;
uint32_t lastMs = 0;
uint32_t detailHash = 0;

uint32_t fnv(uint32_t h, const void* data, size_t n) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}

bool isFresh(uint16_t id) {
  for (uint8_t i = 0; i < freshCount; ++i) {
    if (freshIds[i] == id) return true;
  }
  return false;
}

void snapshot() {
  count = 0;
  monitor::AlertView a;
  while (count < board::kMaxAlerts && monitor::shownAt(count, a)) {
    ids[count] = a.id;
    fresh[count] = isFresh(a.id);
    count++;
  }
  top = scrolled(top, 0, count);
}

uint16_t sevColor(uint8_t sev) { return sev >= 3 ? kMagenta : sev == 2 ? kOrange : kDim; }
const char* sevWord(uint8_t sev) { return sev >= 3 ? "HIGH" : sev == 2 ? "WARNING" : "INFO"; }

// What to do, two short rows of font 1. Plain on purpose (safety text).
void advice(const char* kind, const char*& a, const char*& b) {
  if (!strcmp(kind, "deauth_flood")) {
    a = "Someone may be knocking devices off WiFi.";
    b = "Use mobile data or a cable until it stops.";
  } else if (!strcmp(kind, "evil_twin")) {
    a = "Don't join the open copy. Use the protected";
    b = "network, and HTTPS sites only.";
  } else if (!strcmp(kind, "rogue_ap")) {
    a = "Check the router you trust is the one your";
    b = "devices use. Forget the network if unsure.";
  } else if (!strcmp(kind, "hotspot_clone")) {
    a = "Join DeadPixel only where you can see it.";
    b = "Change the hotspot password if unsure.";
  } else if (!strcmp(kind, "karma")) {
    a = "Turn off auto-join for open networks on";
    b = "your phone and forget ones you don't use.";
  } else if (!strcmp(kind, "tracker")) {
    a = "Check bags, pockets and the car. Your";
    b = "phone's tracker alerts can help find it.";
  } else {
    a = "Open it on your phone for the full story.";
    b = "";
  }
}

// --- List --------------------------------------------------------------------------------

void drawHeader() {
  char buf[24];
  snprintf(buf, sizeof(buf), count == 1 ? "1 ALERT" : "%u ALERTS", count);
  listHeader(buf, top, count);
  shownArmed = monitor::armed();
  button(kMonX, kHeadY + 2, kMonW, kHeadH - 4, shownArmed ? "MONITOR ON" : "MONITOR", shownArmed);
}

uint32_t hashOf(const monitor::AlertView& a, bool isNew) {
  uint32_t h = 2166136261u;
  h = fnv(h, &a.id, 2);
  h = fnv(h, &a.sev, 1);
  h = fnv(h, &isNew, 1);
  const uint32_t mins = (millis() - a.last) / 60000;  // "3 min ago" ticks over
  return fnv(h, &mins, 4);
}

void drawRow(uint8_t slot, const monitor::AlertView* a, bool isNew) {
  const int16_t y = rowClear(slot);
  if (!a) return;
  tft.fillRect(8, y + 4, 4, kRowH - 9, sevColor(a->sev));  // how serious
  if (isNew) tft.fillCircle(kW - 16, y + 15, 4, kMagenta);

  char title[48];
  fitText(title, sizeof(title), a->title, kW - 50, 2);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(isNew ? kText : kDim, kBg);
  tft.drawString(title, 20, y + 2, 2);

  char net[24] = "", age[16], sub[64];
  if (a->ssid[0]) fitText(net, sizeof(net), a->ssid, 130, 1);
  ageText(millis() - a->last, age, sizeof(age));
  snprintf(sub, sizeof(sub), "%s  %s%s%s", sevWord(a->sev), net, net[0] ? "  " : "", age);
  tft.setTextColor(kDim, kBg);
  tft.drawString(sub, 20, y + 20, 1);
}

void drawEmpty() {
  tft.fillRect(0, kRowY, kW, kTabY - kRowY, kBg);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(kText, kBg);
  tft.drawString("No alerts. All quiet.", 12, kRowY + 16, 2);
  tft.setTextColor(kDim, kBg);
  if (monitor::armed()) {
    tft.drawString("Monitor mode is on and listening for", 12, kRowY + 40, 2);
    tft.drawString("attacks and trackers.", 12, kRowY + 58, 2);
  } else {
    tft.drawString("Tap MONITOR to keep watch for attacks", 12, kRowY + 40, 2);
    tft.drawString("on the WiFi around you.", 12, kRowY + 58, 2);
  }
}

void drawList(bool all) {
  if (all) {
    for (uint8_t i = 0; i < kRows; ++i) rowHash[i] = 0;
    shownCount = 0xFFFF;
  }
  if (count != shownCount || monitor::armed() != shownArmed) {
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
    monitor::AlertView a;
    const bool have = idx < count && monitor::findAlert(ids[idx], a);
    const uint32_t h = have ? hashOf(a, fresh[idx]) : 1;
    if (h != rowHash[i]) {
      drawRow(i, have ? &a : nullptr, have && fresh[idx]);
      rowHash[i] = h;
    }
  }
}

// --- Details -----------------------------------------------------------------------------

void detailLive(const monitor::AlertView& a) {
  char buf[40], first[16], last[16];
  ageText(millis() - a.first, first, sizeof(first));
  ageText(millis() - a.last, last, sizeof(last), false);
  snprintf(buf, sizeof(buf), "%s, last %s", first, millis() - a.last < 2000 ? "now" : last);
  kv(2, "Started", buf, kText);
  if (!strcmp(a.kind, "deauth_flood")) {
    snprintf(buf, sizeof(buf), "%lu frames", static_cast<unsigned long>(a.count));
    kv(3, "Seen", buf, kText);
  } else if (!strcmp(a.kind, "karma")) {
    snprintf(buf, sizeof(buf), "%lu names", static_cast<unsigned long>(a.count));
    kv(3, "Answered as", buf, kText);
  }
}

uint32_t detailHashOf(const monitor::AlertView& a) {
  uint32_t h = 2166136261u;
  h = fnv(h, &a.count, 4);
  const uint32_t secs = (millis() - a.last) / 1000;
  return fnv(h, &secs, 4);
}

void drawDetail() {
  monitor::AlertView a;
  if (!monitor::findAlert(detailId, a)) {
    detailTop(nullptr, kText);
    tft.setTextColor(kText, kBg);
    tft.drawString("This alert was dismissed.", 12, kKvY + 8, 2);
    detailHash = 0;
    return;
  }
  detailTop(a.title, sevColor(a.sev));

  char buf[40];
  kv(0, "How serious", sevWord(a.sev), sevColor(a.sev));
  if (a.ssid[0]) {
    fitText(buf, sizeof(buf), a.ssid, kW - kValX - 8, 2);
    if (a.ch) snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), "  ch %u", a.ch);
    kv(1, "Network", buf, kText);
  } else {
    kv(1, "Network", "-", kDim);
  }
  detailLive(a);

  // The note (up to 2 lines) and what to do (2 lines), above the button.
  const int16_t noteY = kKvY + 4 * kKvH + 2;
  const uint8_t used = a.note[0] ? wrapText(a.note, 12, noteY, kW - 24, 2, kText) : 0;
  const char *l1, *l2;
  advice(a.kind, l1, l2);
  const int16_t adviceY = noteY + used * 10 + 3;
  tft.setTextColor(kCyan, kBg);
  tft.drawString(l1, 12, adviceY, 1);
  tft.drawString(l2, 12, adviceY + 10, 1);

  button(kW - 8 - kActW, kActY, kActW, kActH, "DISMISS", false);
  detailHash = detailHashOf(a);
}

}  // namespace

void open() {
  detail = false;
  top = 0;
  // Remember which alerts are new, then mark them all read (calms the LED
  // and the ALERTS tile, as opening alerts on the phone does).
  freshCount = 0;
  monitor::AlertView a;
  for (uint8_t i = 0; i < board::kMaxAlerts && monitor::shownAt(i, a); ++i) {
    if (!a.read) freshIds[freshCount++] = a.id;
  }
  if (freshCount) send(R"({"id":40,"command":"monitor.ack"})");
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
    monitor::AlertView a;
    if (!monitor::findAlert(detailId, a)) {
      if (detailHash) drawDetail();
      return;
    }
    const uint32_t h = detailHashOf(a);
    if (h != detailHash) {
      detailLive(a);
      detailHash = h;
    }
    return;
  }
  if (monitor::armed() != shownArmed) {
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
  monitor::AlertView a;
  const bool have = idx < count && monitor::findAlert(ids[idx], a);
  drawRow(i, have ? &a : nullptr, have && fresh[idx]);
  if (i < kRows) rowHash[i] = have ? hashOf(a, fresh[idx]) : 1;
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
    if (y >= kActY && y < kActY + kActH && x >= kW - 8 - kActW) {
      char json[64];
      snprintf(json, sizeof(json), R"({"id":41,"command":"monitor.dismiss","params":{"id":%u}})", detailId);
      send(json);
      detail = false;
      lastMs = 0;
      draw();  // back to the list (the dismissed alert is gone from it)
      return true;
    }
    return false;
  }
  if (y >= kHeadY && y < kHeadY + kHeadH && x >= kMonX && x < kMonX + kMonW) {
    send(monitor::armed() ? R"({"id":42,"command":"monitor.stop"})" : R"({"id":43,"command":"monitor.start"})");
    return true;
  }
  if (const int8_t dir = headerArrow(x, y)) {
    scroll(dir * kRows);
    return true;
  }
  const int8_t slot = rowAt(y);
  if (slot < 0 || count == 0 || top + slot >= count) return false;
  detailId = ids[top + slot];
  detail = true;
  draw();
  return true;
}

}  // namespace alerts_view
}  // namespace screen
