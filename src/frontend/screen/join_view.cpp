// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// join_view.cpp: More > Network > FIND A NETWORK on the CYD. Picks a
// network from a WiFi scan and joins it, like the phone's Network tab:
//
//   Pick      networks from the last scan, strongest first (hidden ones left
//             out: they need their name typed, which the phone does). SCAN
//             runs wifi.scan again (passive: it only listens). Opening the
//             picker scans if the last results are missing or old.
//   Password  the on-screen keyboard (keyboard.cpp). JOIN sends net.join
//             with the name, password, BSSID and channel; the board saves
//             the network once the join works. Open networks join straight
//             from the list.
//
// The password is only in `pass` while typing; it is wiped as soon as the
// command is sent or the keyboard is left. It is never drawn unless SHOW is
// tapped, and never logged.

#include <Arduino.h>

#include "core/recon/wifi_scanner.h"
#include "frontend/screen/ui.h"

namespace screen {
namespace join_view {
namespace {

constexpr uint32_t kStaleMs = 120000;  // rescan when results are older
#define kScanW (portrait() ? 60 : 76)  // depends on the screen shape
#define kScanX (kUpX - kScanW - 4)

enum class Page : uint8_t { Pick, Password };
Page page = Page::Pick;

// Indices into the scanner's results (visible networks only).
uint8_t idx[64];
uint8_t count = 0;
uint8_t top = 0;
uint16_t shownScan = 0xFFFF;
bool shownRunning = false;

wifi_scanner::Seen picked;
char title[48];
char pass[65];

void wipe(char* p, size_t n) {
  volatile char* v = p;
  for (size_t i = 0; i < n; ++i) v[i] = 0;
}

void snapshot() {
  count = 0;
  wifi_scanner::Seen s;
  for (size_t i = 0; i < wifi_scanner::resultCount() && count < sizeof(idx); ++i) {
    if (wifi_scanner::resultAt(i, s) && s.ssid[0]) idx[count++] = i;
  }
  top = scrolled(top, 0, count);
  shownScan = wifi_scanner::scanCount();
}

// Appends `in` to out as a JSON string body (quotes and backslashes
// escaped, control characters dropped).
void jsonStr(char* out, size_t len, const char* in) {
  size_t n = strlen(out);
  for (const char* p = in; *p && n + 2 < len; ++p) {
    if (static_cast<uint8_t>(*p) < 0x20) continue;
    if (*p == '"' || *p == '\\') out[n++] = '\\';
    out[n++] = *p;
  }
  out[n] = 0;
}

void sendJoin(const char* password) {
  char json[320] = R"({"id":60,"command":"net.join","params":{"ssid":")";
  jsonStr(json, sizeof(json), picked.ssid);
  if (password) {
    strlcat(json, R"(","pass":")", sizeof(json));
    jsonStr(json, sizeof(json), password);
  }
  char tail[64], mac[18];
  macText(picked.bssid, mac);
  snprintf(tail, sizeof(tail), R"(","bssid":"%s","channel":%u}})", mac, picked.channel);
  strlcat(json, tail, sizeof(json));
  send(json);
  wipe(json, sizeof(json));
}

// --- Pick -------------------------------------------------------------------------------

void drawHeader() {
  char buf[24];
  snprintf(buf, sizeof(buf), count == 1 ? "1 NETWORK" : "%u NETWORKS", count);
  listHeader(buf, top, count);
  shownRunning = wifi_scanner::running();
  button(kScanX, kHeadY + 2, kScanW, kHeadH - 4, shownRunning ? "..." : "SCAN", shownRunning);
}

void drawRow(uint8_t slot) {
  const int16_t y = rowClear(slot);
  wifi_scanner::Seen s;
  if (top + slot >= count || !wifi_scanner::resultAt(idx[top + slot], s)) return;
  signalBars(10, y + 22, s.rssi);
  const int16_t tagX = s.open ? pill(kW - 10, y + 9, "OPEN", kOrange, true, kBg) : kW - 10;
  char name[40];
  fitText(name, sizeof(name), s.ssid, tagX - 36, 2);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(kText, kBg);
  tft.drawString(name, 30, y + 2, 2);
  char sub[32];
  snprintf(sub, sizeof(sub), "ch %u  %s", s.channel, s.open ? "no password" : "needs a password");
  tft.setTextColor(kDim, kBg);
  tft.drawString(sub, 30, y + 20, 1);
}

void drawPick() {
  tft.fillRect(0, kBarH, kW, kTabY - kBarH, kBg);
  drawHeader();
  if (count == 0) {
    tft.setTextColor(kText, kBg);
    tft.drawString(wifi_scanner::running() ? "Looking for networks..." : "No networks found.", 12, kRowY + 16, 2);
    tft.setTextColor(kDim, kBg);
    tft.drawString("The scan only listens; it takes a few seconds.", 12, kRowY + 40, 1);
    tft.drawString("Hidden networks: join them from the phone.", 12, kRowY + 52, 1);
    return;
  }
  for (uint8_t i = 0; i < kRows; ++i) drawRow(i);
}

void startScan() { send(R"({"id":61,"command":"wifi.scan"})"); }

}  // namespace

void open() {
  page = Page::Pick;
  top = 0;
  wipe(pass, sizeof(pass));
  snapshot();
  const uint32_t age = wifi_scanner::resultsAgeMs();
  if (!wifi_scanner::running() && (age == 0 || age > kStaleMs)) startScan();
}

void close() {
  wipe(pass, sizeof(pass));
  page = Page::Pick;
}

void draw() {
  if (page == Page::Password) kb::draw();
  else drawPick();
}

void refresh(uint32_t now, bool touching) {
  if (page == Page::Password) {
    kb::refresh(now);
    return;
  }
  if (touching) return;
  if (wifi_scanner::scanCount() != shownScan) {
    snapshot();
    drawPick();
  } else if (wifi_scanner::running() != shownRunning) {
    drawHeader();
    if (count == 0) drawPick();
  }
}

void scroll(int n) {
  if (page != Page::Pick) return;
  const uint8_t t = scrolled(top, n, count);
  if (t == top) return;
  top = t;
  drawHeader();
  for (uint8_t i = 0; i < kRows; ++i) drawRow(i);
}

uint8_t frac = 0;  // pixels past `top` while dragging

void drag(int dy) {
  if (page != Page::Pick) return;
  const uint8_t was = top;
  if (!dragList(top, frac, dy, count)) return;
  if (!smoothRows(drawRow, frac)) {
    frac = 0;
    drawHeader();
    for (uint8_t i = 0; i < kRows; ++i) drawRow(i);
    return;
  }
  if (top != was) drawHeader();
  else scrollBar(top, count);
}

void settle() {
  if (page != Page::Pick) return;
  if (frac) settleList(top, frac, count, drawRow);
  smoothDone();
  drawHeader();
}

int8_t tap(int16_t x, int16_t y) {
  if (page == Page::Password) {
    const int8_t r = kb::tap(x, y);
    if (r < 0) {  // back to the list
      wipe(pass, sizeof(pass));
      page = Page::Pick;
      drawPick();
    } else if (r > 0) {
      sendJoin(pass);
      wipe(pass, sizeof(pass));
      page = Page::Pick;
      return 1;
    }
    return 0;
  }
  if (tapBack(x, y) && y < kHeadY + kHeadH) return -1;
  if (y >= kHeadY && y < kHeadY + kHeadH && x >= kScanX && x < kScanX + kScanW) {
    if (!wifi_scanner::running()) startScan();
    return 0;
  }
  if (const int8_t dir = headerArrow(x, y)) {
    scroll(dir * kRows);
    return 0;
  }
  const int8_t slot = rowAt(y);
  if (slot < 0 || top + slot >= count || !wifi_scanner::resultAt(idx[top + slot], picked)) return 0;
  if (picked.open) {
    sendJoin(nullptr);
    return 1;
  }
  char name[36];
  fitText(name, sizeof(name), picked.ssid, 170, 2);
  snprintf(title, sizeof(title), "Password: %s", name);
  wipe(pass, sizeof(pass));
  kb::begin(title, pass, sizeof(pass), true, "JOIN");
  page = Page::Password;
  kb::draw();
  return 0;
}

}  // namespace join_view
}  // namespace screen
