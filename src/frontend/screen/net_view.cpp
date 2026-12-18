// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// net_view.cpp: More > Network on the CYD. The board's own WiFi connection
// (Stage 7 station mode), the same as the phone's Network tab:
//
//   status   joined / joining / not joined / failed, the network, signal,
//            address, how long
//   LEAVE    net.leave: disconnect, keep the saved network
//   REJOIN   net.join with the saved network's name (the board uses the
//            saved password itself; the screen never sees it)
//   FORGET   net.forget: disconnect and erase the saved network. Tap twice:
//            the first tap asks, the second does it.
//   Rejoin at power-up   net.auto {on}
//
// Reads station::view() directly; the commands go over the bus like the
// phone's, so the radio rules apply the same way.

#include <Arduino.h>

#include "core/net/station.h"
#include "frontend/screen/ui.h"

namespace screen {
namespace net_view {
namespace {

constexpr uint32_t kRefreshMs = 1000;
constexpr uint32_t kConfirmMs = 3000;  // how long "TAP AGAIN" waits
#define kActY (kTabY - 36)  // these follow the screen shape
#define kActW ((kW - 24) / 2)
constexpr int16_t kActH = 32;
constexpr int16_t kAutoY = kKvY + 5 * kKvH + 4, kAutoH = 24;

uint32_t lastMs = 0;
uint32_t shownHash = 0;
uint32_t forgetAskedMs = 0;  // first FORGET tap (0 = not asked)
bool picking = false;        // JOIN NEW is open (join_view draws)
constexpr int16_t kNewW = 96;
#define kNewX (kW - 104)

uint32_t fnv(uint32_t h, const void* data, size_t n) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}

bool active(const station::View& v) { return !strcmp(v.state, "joined") || !strcmp(v.state, "joining"); }

uint32_t hashOf(const station::View& v) {
  uint32_t h = 2166136261u;
  h = fnv(h, v.state, strlen(v.state));
  h = fnv(h, v.ssid, strlen(v.ssid));
  h = fnv(h, v.error, strlen(v.error));
  const uint8_t bars = barsOf(v.rssi);
  h = fnv(h, &bars, 1);
  h = fnv(h, &v.ip, 4);
  const uint32_t mins = v.sinceS / 60;
  h = fnv(h, &mins, 4);
  h = fnv(h, &v.attempt, 1);
  h = fnv(h, &v.saved, 1);
  h = fnv(h, v.savedSsid, strlen(v.savedSsid));
  h = fnv(h, &v.autoJoin, 1);
  const bool asking = forgetAskedMs != 0;
  return fnv(h, &asking, 1);
}

void toggle(int16_t x, int16_t y, bool on) {
  tft.fillRoundRect(x, y, 40, 20, 10, on ? kCyan : kLine);
  tft.fillCircle(on ? x + 30 : x + 10, y + 10, 7, on ? kTerm : kDim);
}

void drawBody(const station::View& v) {
  tft.fillRect(0, kKvY, kW, kTabY - kKvY, kBg);
  char buf[48], name[40];
  const bool joined = !strcmp(v.state, "joined");

  if (joined) kv(0, "Status", "Joined", kCyan);
  else if (!strcmp(v.state, "joining")) {
    snprintf(buf, sizeof(buf), "Joining (try %u)", v.attempt ? v.attempt : 1);
    kv(0, "Status", buf, kText);
  } else if (!strcmp(v.state, "failed")) {
    kv(0, "Status", "Couldn't join", kOrange);
  } else {
    kv(0, "Status", "Not joined", kDim);
  }

  if (active(v) || v.ssid[0]) {
    fitText(name, sizeof(name), v.ssid, kW - kValX - 8, 2);
    kv(1, "Network", name, kText);
  } else {
    kv(1, "Network", "-", kDim);
  }

  if (joined) {
    static const char* const kWords[5] = {"very weak", "weak", "fair", "good", "strong"};
    snprintf(buf, sizeof(buf), "     %d dBm, %s", v.rssi, kWords[barsOf(v.rssi)]);
    kv(2, "Signal", buf, kText);
    signalBars(kValX, kKvY + 2 * kKvH + 13, v.rssi);
    const uint8_t* ip = reinterpret_cast<const uint8_t*>(&v.ip);
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u  ch %u", ip[0], ip[1], ip[2], ip[3], v.channel);
    kv(3, "Address", buf, kText);
    char age[16];
    ageText(v.sinceS * 1000, age, sizeof(age), false);
    kv(4, "Joined for", age, kText);
  } else if (!strcmp(v.state, "failed") && v.error[0]) {
    tft.setTextColor(kOrange, kBg);
    wrapText(v.error, 12, kKvY + 2 * kKvH + 2, kW - 24, 2, kOrange);
  } else if (v.saved) {
    fitText(name, sizeof(name), v.savedSsid, kW - kValX - 8, 2);
    kv(2, "Saved", name, kText);
  } else {
    wrapText("No network saved. Tap JOIN NEW to pick one and type its password.", 12, kKvY + 2 * kKvH + 2,
             kW - 24, 3, kDim);
  }

  if (v.saved) {
    tft.fillRect(0, kAutoY, kW, kAutoH, kBg);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(kText, kBg);
    tft.drawString("Rejoin at power-up", 12, kAutoY + kAutoH / 2, 2);
    tft.setTextDatum(TL_DATUM);
    toggle(kW - 52, kAutoY + 2, v.autoJoin);
  }

  // Buttons: LEAVE or REJOIN on the left, FORGET on the right.
  if (active(v)) button(8, kActY, kActW, kActH, "LEAVE", true);
  else if (v.saved) button(8, kActY, kActW, kActH, "REJOIN", false);
  if (v.saved) {
    const bool asking = forgetAskedMs != 0;
    button(kW - 8 - kActW, kActY, kActW, kActH, asking ? "SURE? TAP AGAIN" : "FORGET", asking);
  }
}

}  // namespace

void open() {
  if (picking) join_view::close();
  picking = false;
  forgetAskedMs = 0;
  shownHash = 0;
}

void draw() {
  if (picking) {
    join_view::draw();
    return;
  }
  lastMs = millis();
  detailTop("Network", kText);
  station::View v;
  station::view(v);
  if (!active(v)) button(kNewX, kBackY, kNewW, kBackH - 4, "JOIN NEW", false);
  drawBody(v);
  shownHash = hashOf(v);
}

void refresh(uint32_t now, bool touching) {
  if (picking) {
    join_view::refresh(now, touching);
    return;
  }
  if (forgetAskedMs && now - forgetAskedMs >= kConfirmMs) forgetAskedMs = 0;
  if (now - lastMs < kRefreshMs) return;
  lastMs = now;
  station::View v;
  station::view(v);
  const uint32_t h = hashOf(v);
  if (h == shownHash) return;
  drawBody(v);
  shownHash = h;
}

void scroll(int rows) {
  if (picking) join_view::scroll(rows);
}

void drag(int dy) {
  if (picking) join_view::drag(dy);
}

void settle() {
  if (picking) join_view::settle();
}

// true = the tap was BACK (the caller goes back to the More menu).
bool tap(int16_t x, int16_t y) {
  if (picking) {
    if (join_view::tap(x, y) != 0) {  // back, or the join was sent
      picking = false;
      shownHash = 0;
      draw();
    }
    return false;
  }
  if (tapBack(x, y)) return true;
  station::View v;
  station::view(v);
  if (!active(v) && y >= kBackY && y < kBackY + kBackH && x >= kNewX) {
    picking = true;
    join_view::open();
    join_view::draw();
    return false;
  }
  if (v.saved && y >= kAutoY && y < kAutoY + kAutoH && x >= kW - 70) {
    send(v.autoJoin ? R"({"id":50,"command":"net.auto","params":{"on":false}})"
                    : R"({"id":51,"command":"net.auto","params":{"on":true}})");
    lastMs = 0;
    return false;
  }
  if (y < kActY || y >= kActY + kActH) return false;
  if (x < kW / 2) {
    if (active(v)) {
      send(R"({"id":52,"command":"net.leave"})");
    } else if (v.saved) {
      char json[160], name[68];
      // The saved name goes back as JSON: escape quotes and backslashes.
      size_t n = 0;
      for (const char* p = v.savedSsid; *p && n + 2 < sizeof(name); ++p) {
        if (*p == '"' || *p == '\\') name[n++] = '\\';
        name[n++] = *p;
      }
      name[n] = 0;
      snprintf(json, sizeof(json), R"({"id":53,"command":"net.join","params":{"ssid":"%s"}})", name);
      send(json);
    }
  } else if (v.saved) {
    if (forgetAskedMs) {
      forgetAskedMs = 0;
      send(R"({"id":54,"command":"net.forget"})");
    } else {
      forgetAskedMs = millis();
    }
  }
  lastMs = 0;  // show the change straight away
  return false;
}

}  // namespace net_view
}  // namespace screen
