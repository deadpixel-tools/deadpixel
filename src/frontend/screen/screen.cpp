// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// screen.cpp: CYD touchscreen UI: splash, top bar, tab bar, touch, toasts,
// the Home and More tabs. The list tabs live in wifi_view.cpp, bt_view.cpp
// and alerts_view.cpp (shared list helpers: ui_list.cpp). Layout follows the CYD screen
// mockup (320 x 240, landscape). Shared colours and helpers: ui.h.
//
//   y   0- 19  top bar: logo mark, DEADPIXEL, DEMO / alerts / radio mode
//   y  20-205  the open tab
//   y 206-239  tab bar: HOME WIFI BT ALERTS MORE (64 px each)
//
// Colours are the UI kit's Synthwave tokens (docs/ui-kit/tokens.json),
// turned into the screen's 16-bit colours. Fonts are TFT_eSPI's built-in
// bitmap fonts for now (1 = 6x8, 2 = 16 px, 4 = 26 px numbers).
//
// Buttons send bus commands as client kScreenClientId, so the screen gets the
// same answers and refusals as the phone; replies come back through a sink
// and show as a short note (a "toast") over the top of the tab.

#include "frontend/screen/screen.h"
#include "frontend/screen/ui.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>

#include "core/lockout.h"
#include "core/bus.h"
#include "core/config.h"
#include "core/net/station.h"
#include "core/log.h"
#include "core/radio.h"
#include "core/recon/ble_scanner.h"
#include "core/recon/demo.h"
#include "core/recon/devices.h"
#include "core/recon/monitor.h"
#include "core/recon/sniffer.h"
#include "hal/board.h"
#include "transport/wifi_ap.h"

namespace screen {

TFT_eSPI display;
TFT_eSPI* canvas = &display;

namespace {

// Sizes that follow the screen's shape (landscape / portrait, setLayout()).
#define kTabW (kW / 5)

// Home: 2 x 2 tiles, then the radio buttons above the tab bar.
#define kTileW ((kW - 24) / 2)
#define kTileH (portrait() ? 64 : 48)
#define kTileX1 (16 + kTileW)
#define kTileY1 (kTileY0 + kTileH + 6)
#define kBtnY (kTabY - 56)
#define kBtnW ((kW - 38) / 3)
#define kBtnX(i) (8 + (i) * (kBtnW + 11))
constexpr int16_t kTileX0 = 8, kTileY0 = 26, kBtnH = 32;

// --- Timing ------------------------------------------------------------------

constexpr uint32_t kTouchPollMs = 15;
constexpr uint32_t kRefreshMs = 500;      // numbers and bar
constexpr uint32_t kToastMs = 3500;
// Screen off after no touch for this long (More tab; 0 = never).
constexpr uint32_t kScreenOffMs[4] = {30000, 120000, 300000, 0};
const char* const kScreenOffNames[4] = {"30 S", "2 MIN", "5 MIN", "NEVER"};
constexpr uint32_t kSplashMinMs = 900;

// Backlight PWM (LEDC). Channel 7 is unused elsewhere in the firmware.
constexpr uint8_t kBlChannel = 7;
// Brightness steps (More tab), of 255.
constexpr uint8_t kBlLevels[3] = {40, 120, 220};
const char* const kBlNames[3] = {"LOW", "MEDIUM", "HIGH"};

constexpr uint32_t kScreenClientId = lockout::kScreenClientId;  // wired: trusted while locked

SPIClass touchSpi(VSPI);
XPT2046_Touchscreen touch(board::kTouchCs, board::kTouchIrq);

enum class Tab : uint8_t { Home, Wifi, Bt, Alerts, More };
const char* const kTabNames[5] = {"HOME", "WIFI", "BT", "ALERTS", "MORE"};
Tab tab = Tab::Home;

// What the screen shows; compared each refresh to redraw only what changed.
struct Live {
  radio::User holder = radio::User::None;
  bool armed = false;
  bool sniffing = false;
  bool ble = false;
  bool demo = false;
  uint16_t unread = 0;
  uint8_t phones = 0;
  uint16_t aps = 0, clients = 0, bleDevices = 0;
};
Live shown;
bool needFull = true;   // whole screen
bool needTab = false;   // the open tab only (e.g. after a toast)

uint32_t splashMs = 0;
bool booted = false;
uint32_t lastPollMs = 0, lastRefreshMs = 0, lastTouchMs = 0;
bool backlightOn = true;

bool fingerDown = false;
int16_t tapX = 0, tapY = 0;
uint32_t downMs = 0;
// Dragging up/down scrolls a list pixel by pixel (ui_list.cpp); a drag is never
// also a tap.
constexpr int16_t kDragStartPx = 10;
// Resistive touch loses contact for a sample or two mid-drag. The finger
// counts as lifted only after this long with no contact, so a drag doesn't
// break into a string of taps.
constexpr uint32_t kLiftMs = 70;
int16_t downY = 0, dragY = 0;
bool dragging = false;
int16_t smoothY = 0;

bool inverted = false;   // colour inversion (config, More tab)
uint8_t brightness = 2;  // kBlLevels step (config)
uint8_t offStep = 1;     // kScreenOffMs step (config)

// More is a menu; its pages open over it.
enum class MorePage : uint8_t { Menu, Network, Screen };
MorePage morePage = MorePage::Menu;
uint32_t moreHash = 0, moreMs = 0;  // menu: redraw when the network row changes

// More > Screen rows: invert toggle, brightness, screen-off time.
// Landscape: label and picker side by side. Portrait: picker under the label.
constexpr int16_t kInvRowY = kRowY + 2, kInvRowH = 34, kSegH = 26;
constexpr int16_t kBriRowY = kInvRowY + kInvRowH + 6;
#define kSegStep (portrait() ? 60 : 46)
#define kOffRowY (kBriRowY + kSegStep)
#define kRotRowY (kOffRowY + kSegStep)
#define kSegDy (portrait() ? 20 : 0)  // picker below the row's top
#define kSegX (portrait() ? 32 : 120)
#define kSegW (kW - kSegX - 10)
const char* const kRotNames[2] = {"LANDSCAPE", "PORTRAIT"};

// Toast: written by the bus sink, drawn from update().
char toastText[64] = "";
uint16_t toastColor = kText;
bool toastPending = false;
uint32_t toastUntil = 0;

// A new alert flashes the top bar magenta twice (4 steps of 150 ms).
uint8_t flashSteps = 0;
uint32_t flashMs = 0;

// --- Drawing helpers ---------------------------------------------------------

void backlight(bool on) {
  backlightOn = on;
  ledcWrite(kBlChannel, on ? kBlLevels[brightness] : 0);
}

void mark(int16_t x, int16_t y, int16_t cell, uint16_t lit, uint16_t dead) {
  // The DeadPixel mark: a lit square with a dead centre pixel.
  tft.fillRect(x, y, cell, cell, lit);
  const int16_t d = cell / 5;
  tft.fillRect(x + 2 * d, y + 2 * d, d, d, dead);
}

struct Mode {
  const char* text;
  uint16_t color;
};

Mode modeOf(const Live& l) {
  switch (l.holder) {
    case radio::User::Listen:    return {l.armed ? "MONITOR MODE" : "LISTENING WIFI", kCyan};
    case radio::User::Bluetooth: return {"SCANNING BT", kPurple};
    case radio::User::Hunt:      return {"HUNTING", kMagenta};
    case radio::User::Scan:      return {"SCANNING WIFI", kCyan};
    case radio::User::Station:   return {"ON A NETWORK", kCyan};
    case radio::User::None:      break;
  }
  return {l.armed ? "MONITOR WAITING" : "IDLE", kDim};
}

// A dark chip on the bar: a coloured dot and the mode in its colour.
int16_t modeChip(int16_t xRight, const char* text, uint16_t color) {
  const int16_t w = orbWidth(text, Font::S) + 16;
  const int16_t x = xRight - w;
  tft.fillRoundRect(x, 3, w, kPillH, 7, kTerm);
  tft.fillCircle(x + 6, 3 + kPillH / 2, 2, color);
  orb(text, x + 11, 3 + kPillH / 2, Font::S, color, kTerm, ML_DATUM);
  return x;
}

void drawBar(const Live& l, bool flash = false) {
  if (flash) tft.fillRect(0, 0, kW, kBarH, kMagenta);
  else hGradient(0, 0, kW, kBarH, kMagenta, kPurple, kRaised);
  mark(6, 5, 10, kTerm, kMagenta);

  int16_t x = kW - 4;
  const Mode m = modeOf(l);
  x = modeChip(x, m.text, m.color) - 3;
  if (l.unread) {
    char buf[8];
    snprintf(buf, sizeof(buf), "%u", l.unread);
    x = pill(x, 3, buf, kOrange, true) - 3;
  }
  if (l.demo) x = pill(x, 3, "DEMO", kOrange, true);
  // The wordmark, if the chips left room for it (portrait often doesn't).
  if (21 + orbWidth("DEADPIXEL", Font::M) + 6 <= x) orbOnBar("DEADPIXEL", 21, 4, Font::M, kTerm);
}

const Icon kTabIcons[5] = {Icon::Home, Icon::Wifi, Icon::Bt, Icon::Alert, Icon::More};

void drawTabs() {
  tft.fillRect(0, kTabY, kW, kTabH, kTerm);
  tft.drawFastHLine(0, kTabY, kW, kLine);
  for (uint8_t i = 0; i < 5; ++i) {
    const int16_t x = i * kTabW;
    const bool on = static_cast<uint8_t>(tab) == i;
    if (on) {
      vGradient(x, kTabY + 1, kTabW, kTabH - 1, rgb(0x2a0d3a), kTerm);
      tft.fillRect(x, kTabY + 1, kTabW, 2, kMagenta);
    }
    const uint16_t c = on ? kMagenta : kDim;
    const bool label = orbWidth(kTabNames[i], Font::S) <= kTabW - 4;  // portrait: icons only
    icon(kTabIcons[i], x + kTabW / 2, kTabY + (label ? 12 : 17), c);
    if (label) orb(kTabNames[i], x + kTabW / 2, kTabY + 26, Font::S, c, on ? mix(rgb(0x2a0d3a), kTerm, 200) : kTerm, MC_DATUM);
  }
}

void clearContent() { tft.fillRect(0, kBarH, kW, kTabY - kBarH, kBg); }

// Turn the screen (landscape / portrait) and redraw everything.
void applyShape(bool tall) {
  setLayout(tall);
  tft.fillScreen(kBg);
  needFull = true;
}

// --- Home ----------------------------------------------------------------------

// The sunset behind the Home buttons: a striped sun on the horizon and a
// perspective grid, drawn row by row so any band of it can be repainted
// (under a button whose glow went off, or behind the hint line).
#define kHorizonY (kTabY - 66)
constexpr int16_t kSunR = 24;

void backdrop(int16_t y0, int16_t y1) {
  const uint16_t grid = mix(kPurple, kBg, 120);
  y0 = max<int16_t>(y0, kHorizonY - kSunR);
  y1 = min<int16_t>(y1, kTabY - 1);
  for (int16_t y = y0; y <= y1; ++y) {
    tft.drawFastHLine(0, y, kW, kBg);
    if (y < kHorizonY) {
      // Sun: orange at the top to magenta at the horizon, with stripes.
      const int16_t dy = kHorizonY - y;
      const bool gap = dy < 14 && dy % 4 == 1;
      if (!gap) {
        const int16_t half = static_cast<int16_t>(sqrtf(static_cast<float>(kSunR * kSunR - dy * dy)));
        const uint16_t c = mix(mix(kOrange, kMagenta, 255 - dy * 255 / kSunR), kBg, 110);
        tft.drawFastHLine(kW / 2 - half, y, 2 * half + 1, c);
      }
      continue;
    }
    // Horizontal grid lines, closer together near the horizon.
    const int16_t d = y - kHorizonY;
    for (int16_t k = 0, gy = 0; gy <= d; ++k, gy = k * k * 2) {
      if (gy == d) tft.drawFastHLine(0, y, kW, grid);
    }
    // Lines fanning out from the vanishing point.
    const int16_t span = kTabY - kHorizonY;
    for (int8_t k = -6; k <= 6; ++k) {
      const int16_t xa = kW / 2 + k * 40 * d / span, xb = kW / 2 + k * 40 * (d + 1) / span;
      tft.drawFastHLine(min(xa, xb), y, abs(xb - xa) + 1, grid);
    }
  }
}

struct TileLook {
  const char* label;
  const char* shortLabel;  // narrow tiles (portrait)
  Icon icon;
};
const TileLook kTiles[4] = {{"WIFI NETWORKS", "WIFI", Icon::Wifi},
                            {"PHONES, LAPTOPS", "PHONES", Icon::Phone},
                            {"BLUETOOTH", "BLUETOOTH", Icon::Bt},
                            {"ALERTS", "ALERTS", Icon::Alert}};

// One Home tile, whole: card (glowing in `color` when it's live), label,
// icon and number. Redrawn whole when anything on it changes, so the
// gradient behind the number stays clean.
void tile(uint8_t i, uint16_t value, uint16_t color, bool live) {
  const int16_t x = (i % 2) ? kTileX1 : kTileX0;
  const int16_t y = (i / 2) ? kTileY1 : kTileY0;
  card(x, y, kTileW, kTileH, 8, live ? color : kLine);
  const uint16_t top = rgb(0x22103a), mid = mix(top, rgb(0x140828), 160);
  const char* label = kTiles[i].label;
  if (orbWidth(label, Font::S) > kTileW - 30) label = kTiles[i].shortLabel;
  orb(label, x + 8, y + 6, Font::S, kDim, top);
  icon(kTiles[i].icon, x + kTileW - 14, y + 12, live ? color : kFaint);
  char buf[8];
  snprintf(buf, sizeof(buf), "%u", value);
  orb(buf, x + 8, y + kTileH - 28, Font::L, live ? color : (color == kFaint ? kFaint : kText), mid);
}

void homeButtons(const Live& l) {
  backdrop(kBtnY - 2, kBtnY + kBtnH + 2);
  button(kBtnX(0), kBtnY, kBtnW, kBtnH, "WIFI", l.sniffing);
  button(kBtnX(1), kBtnY, kBtnW, kBtnH, kBtnW >= 90 ? "BLUETOOTH" : "BT", l.ble);
  button(kBtnX(2), kBtnY, kBtnW, kBtnH, "STOP", false);
}

void homeHint(const Live& l) {
  backdrop(kTabY - 18, kTabY - 7);
  char buf[64];
  snprintf(buf, sizeof(buf), "%s  phone: 192.168.4.1  %u joined", wifi_ap::ssid().c_str(), l.phones);
  if (tft.textWidth(buf, 1) > kW - 8) snprintf(buf, sizeof(buf), "phone: 192.168.4.1  %u joined", l.phones);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(kDim);  // no background: the grid shows through
  tft.drawString(buf, kW / 2, kTabY - 16, 1);
  tft.setTextDatum(TL_DATUM);
}

void homeTiles(const Live& l, const Live* was) {
  if (!was || was->sniffing != l.sniffing || was->aps != l.aps) tile(0, l.aps, kCyan, l.sniffing);
  if (!was || was->sniffing != l.sniffing || was->clients != l.clients) tile(1, l.clients, kCyan, l.sniffing);
  if (!was || was->ble != l.ble || was->sniffing != l.sniffing || was->bleDevices != l.bleDevices)
    tile(2, l.bleDevices, l.ble ? kPurple : (l.sniffing ? kFaint : kText), l.ble);
  if (!was || was->unread != l.unread) tile(3, l.unread, kOrange, l.unread != 0);
}

void drawHome(const Live& l) {
  backdrop(kBarH, kTabY - 1);
  homeTiles(l, nullptr);
  homeButtons(l);
  homeHint(l);
}

// --- More ---------------------------------------------------------------------------

void toggle(int16_t x, int16_t y, bool on) {
  tft.fillRoundRect(x, y, 40, 20, 10, on ? kCyan : kLine);
  tft.fillCircle(on ? x + 30 : x + 10, y + 10, 7, on ? kTerm : kDim);
}

void drawInvertRow() {
  tft.fillRect(0, kInvRowY, kW, kInvRowH, kBg);
  icon(Icon::Invert, 18, kInvRowY + kInvRowH / 2, kPurple);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(kText, kBg);
  tft.drawString("Invert colours", 32, kInvRowY + kInvRowH / 2, 2);
  tft.setTextDatum(TL_DATUM);
  toggle(kW - 52, kInvRowY + (kInvRowH - 20) / 2, inverted);
  tft.drawFastHLine(8, kInvRowY + kInvRowH, kW - 16, kLine);
}

void drawSegRow(int16_t y, Icon ic, const char* label, const char* const* names, uint8_t n, uint8_t sel) {
  tft.fillRect(0, y, kW, kSegDy + kSegH + 12, kBg);
  const int16_t mid = portrait() ? y + 8 : y + kSegH / 2;
  icon(ic, 18, mid, kPurple);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(kText, kBg);
  tft.drawString(label, 32, mid + 1, 2);
  tft.setTextDatum(TL_DATUM);
  segments(kSegX, y + kSegDy, kSegW, kSegH, names, n, sel);
  tft.drawFastHLine(8, y + kSegDy + kSegH + 10, kW - 16, kLine);
}

void drawBrightRow() { drawSegRow(kBriRowY, Icon::Sun, "Brightness", kBlNames, 3, brightness); }
void drawOffRow() { drawSegRow(kOffRowY, Icon::Clock, "Screen off", kScreenOffNames, 4, offStep); }
void drawRotRow() { drawSegRow(kRotRowY, Icon::Screen, "Shape", kRotNames, 2, portrait() ? 1 : 0); }

void drawScreenPage() {
  detailTop("Screen", kText);
  button(kW - 104, kBackY, 96, kBackH - 4, "CALIBRATE", false);
  drawInvertRow();
  drawBrightRow();
  drawOffRow();
  drawRotRow();
  if (portrait()) {
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(kDim, kBg);
    tft.drawString("Saved on the board.", 32, kRotRowY + kSegDy + kSegH + 16, 1);
  }
}

// The menu's Network line: "Joined: Example_Home" etc.
void networkLine(char* out, size_t len, uint32_t* hash) {
  station::View v;
  station::view(v);
  char name[40];
  fitText(name, sizeof(name), v.ssid[0] ? v.ssid : v.savedSsid, 200, 1);
  if (!strcmp(v.state, "joined")) snprintf(out, len, "Joined: %s", name);
  else if (!strcmp(v.state, "joining")) snprintf(out, len, "Joining %s...", name);
  else if (!strcmp(v.state, "failed")) snprintf(out, len, "Couldn't join %s", name);
  else if (v.saved) snprintf(out, len, "Not joined (saved: %s)", name);
  else snprintf(out, len, "Not joined");
  if (hash) {
    uint32_t h = 2166136261u;
    for (const char* p = out; *p; ++p) h = (h ^ static_cast<uint8_t>(*p)) * 16777619u;
    *hash = h;
  }
}

void menuRow(uint8_t slot, Icon ic, const char* title, const char* sub, bool opens) {
  const int16_t y = rowClear(slot);
  icon(ic, 18, y + 15, kPurple);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(kText, kBg);
  tft.drawString(title, 34, y + 2, 2);
  tft.setTextColor(kDim, kBg);
  tft.drawString(sub, 34, y + 20, 1);
  if (opens) orb(">", kW - 16, y + 15, Font::M, kCyan, kBg, MC_DATUM);
}

void drawMenuNetworkRow() {
  char line[64];
  networkLine(line, sizeof(line), &moreHash);
  menuRow(0, Icon::Wifi, "Network", line, true);
}

void drawMoreMenu() {
  tft.fillRect(0, kBarH, kW, kTabY - kBarH, kBg);
  titleBand("MORE");
  drawMenuNetworkRow();
  menuRow(1, Icon::Screen, "Screen", "Brightness, screen off, colours", true);
  char buf[64];
  snprintf(buf, sizeof(buf), "%u KB free memory, up %lu min", static_cast<unsigned>(ESP.getFreeHeap() / 1024),
           static_cast<unsigned long>(millis() / 60000));
  menuRow(2, Icon::Chip, "Board", buf, false);
  menuRow(3, Icon::Log, "Coming next", "Scan, Hunt, Monitor, Devices, Settings", false);
}

void drawMore() {
  moreMs = millis();
  switch (morePage) {
    case MorePage::Menu:    drawMoreMenu(); break;
    case MorePage::Network: net_view::draw(); break;
    case MorePage::Screen:  drawScreenPage(); break;
  }
}

void refreshMore(uint32_t now) {
  if (morePage == MorePage::Network) {
    net_view::refresh(now, fingerDown);
    return;
  }
  if (morePage != MorePage::Menu || now - moreMs < 1000) return;
  moreMs = now;
  char line[64];
  uint32_t h;
  networkLine(line, sizeof(line), &h);
  if (h != moreHash) drawMenuNetworkRow();
}

void setInverted(bool on) {
  inverted = on;
  tft.invertDisplay(on);
  config::setScreenInverted(on);
  LOGI("screen", "colours %s", on ? "inverted" : "normal");
}

void drawTab(const Live& l) {
  clearContent();
  switch (tab) {
    case Tab::Home:   drawHome(l); break;
    case Tab::Wifi:   wifi_view::draw(); break;
    case Tab::Bt:     bt_view::draw(); break;
    case Tab::Alerts: alerts_view::draw(); break;
    case Tab::More:   drawMore(); break;
  }
}

void drawToast() {
  card(8, kBarH + 4, kW - 16, 26, 7, toastColor);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(kText);
  tft.drawString(toastText, 18, kBarH + 17, 2);
  tft.setTextDatum(TL_DATUM);
}

// --- State -------------------------------------------------------------------------

Live sample() {
  Live l;
  l.holder = radio::holder();
  l.armed = monitor::armed();
  l.sniffing = sniffer::running();
  l.ble = ble::running();
  l.demo = demo::enabled();
  l.unread = static_cast<uint16_t>(monitor::unreadCount());
  l.phones = wifi_ap::stationCount();
  size_t aps = 0, clients = 0;
  devices::counts(aps, clients);
  l.aps = aps;
  l.clients = clients;
  l.bleDevices = ble::deviceCount();
  return l;
}

void refresh() {
  const Live l = sample();
  if (needFull) {
    tft.fillScreen(kBg);
    drawBar(l);
    drawTabs();
    drawTab(l);
    needFull = needTab = false;
  } else {
    if (l.holder != shown.holder || l.armed != shown.armed || l.unread != shown.unread || l.demo != shown.demo)
      drawBar(l);
    if (needTab) {
      drawTab(l);
      needTab = false;
    } else if (tab == Tab::Home) {
      homeTiles(l, &shown);
      if (l.sniffing != shown.sniffing || l.ble != shown.ble) homeButtons(l);
      if (l.phones != shown.phones) homeHint(l);
    } else if (tab == Tab::Wifi) {
      wifi_view::refresh(millis(), fingerDown);
    } else if (tab == Tab::Bt) {
      bt_view::refresh(millis(), fingerDown);
    } else if (tab == Tab::Alerts) {
      alerts_view::refresh(millis(), fingerDown);
    } else if (tab == Tab::More) {
      refreshMore(millis());
    }
  }
  // A new alert wakes the screen.
  if (l.unread > shown.unread) {
    flashSteps = 4;  // flash the bar for the new alert
    flashMs = millis();
  }
  if (l.unread > shown.unread && !backlightOn) {
    backlight(true);
    lastTouchMs = millis();
  }
  shown = l;
}

void toast(const char* text, uint16_t color) {
  snprintf(toastText, sizeof(toastText), "%s", text);
  toastColor = color;
  toastPending = true;
}

// --- Commands --------------------------------------------------------------------

// Replies to the screen's own commands: show refusals and "paused" notes.
void onReply(uint32_t clientId, const String& json) {
  if (clientId != kScreenClientId) return;
  JsonDocument filter;
  filter["ok"] = true;
  filter["error"] = true;
  filter["data"]["paused"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, json, DeserializationOption::Filter(filter))) return;
  if (!(doc["ok"] | false)) {
    const char* err = doc["error"] | "refused";
    toast(err, kOrange);
    return;
  }
  const char* paused = doc["data"]["paused"] | "";
  if (strcmp(paused, "wifi") == 0) toast("WiFi listening paused: one at a time", kOrange);
  else if (strcmp(paused, "bluetooth") == 0) toast("Bluetooth stopped: one at a time", kOrange);
}

void pressButton(uint8_t i) {
  switch (i) {
    case 0: send(R"({"id":1,"command":"sniff.start","params":{"mode":"sweep"}})"); break;
    case 1: send(R"({"id":2,"command":"ble.start"})"); break;
    case 2:
      if (radio::holder() == radio::User::Hunt) send(R"({"id":3,"command":"hunt.stop"})");
      if (sniffer::running()) send(R"({"id":4,"command":"sniff.stop"})");
      if (ble::running()) send(R"({"id":5,"command":"ble.stop"})");
      break;
  }
}

// --- Touch -----------------------------------------------------------------------

void openTab(Tab t) {
  if (tab == Tab::More && morePage == MorePage::Network) net_view::open();  // wipes a half-typed password
  if (t == Tab::Wifi) wifi_view::open();
  else if (t == Tab::Bt) bt_view::open();
  else if (t == Tab::Alerts) alerts_view::open();
  else if (t == Tab::More) morePage = MorePage::Menu;
  const bool resets = t != Tab::Home;  // tapping it again goes back to its top
  if (t == tab && !resets) return;
  tab = t;
  drawTabs();
  needTab = true;
  toastUntil = 0;
}

void onTap(int16_t x, int16_t y) {
  if (y >= kTabY) {
    // Tapping a list tab, even the open one, goes back to its list.
    openTab(static_cast<Tab>(constrain(x / kTabW, 0, 4)));
    return;
  }
  switch (tab) {
    case Tab::Wifi:   wifi_view::tap(x, y); return;
    case Tab::Bt:     bt_view::tap(x, y); return;
    case Tab::Alerts: alerts_view::tap(x, y); return;
    default: break;
  }
  // Home: each tile opens its tab.
  if (tab == Tab::Home && y >= kTileY0 && y < kTileY1 + kTileH) {
    const bool right = x >= kTileX1;
    if (y < kTileY0 + kTileH) openTab(Tab::Wifi);
    else if (y >= kTileY1) openTab(right ? Tab::Alerts : Tab::Bt);
    return;
  }
  if (tab == Tab::More && morePage == MorePage::Menu) {
    const int8_t slot = rowAt(y);
    if (slot == 0) {
      morePage = MorePage::Network;
      net_view::open();
      needTab = true;
    } else if (slot == 1) {
      morePage = MorePage::Screen;
      needTab = true;
    }
    return;
  }
  if (tab == Tab::More && morePage == MorePage::Network) {
    if (net_view::tap(x, y)) {
      morePage = MorePage::Menu;
      needTab = true;
    }
    return;
  }
  if (tab == Tab::More) {
    if (tapBack(x, y)) {
      morePage = MorePage::Menu;
      needTab = true;
    } else if (y >= kBackY && y < kBackY + kBackH && x >= kW - 104) {
      cal::start();
    } else if (y >= kInvRowY && y < kInvRowY + kInvRowH) {
      setInverted(!inverted);
      drawInvertRow();
    } else if (y >= kRotRowY + kSegDy - 4 && y < kRotRowY + kSegDy + kSegH + 4) {
      const int8_t s = segmentAt(x, kSegX, kSegW, 2);
      if (s >= 0 && (s == 1) != portrait()) {
        config::setScreenPortrait(s == 1);
        applyShape(s == 1);
      }
    } else if (y >= kBriRowY + kSegDy - 4 && y < kBriRowY + kSegDy + kSegH + 4) {
      const int8_t s = segmentAt(x, kSegX, kSegW, 3);
      if (s >= 0 && s != brightness) {
        brightness = s;
        config::setScreenBrightness(brightness);
        backlight(true);
        drawBrightRow();
      }
    } else if (y >= kOffRowY + kSegDy - 4 && y < kOffRowY + kSegDy + kSegH + 4) {
      const int8_t s = segmentAt(x, kSegX, kSegW, 4);
      if (s >= 0 && s != offStep) {
        offStep = s;
        config::setScreenTimeout(offStep);
        drawOffRow();
      }
    }
    return;
  }
  if (tab == Tab::Home && y >= kBtnY && y < kBtnY + kBtnH) {
    for (uint8_t i = 0; i < 3; ++i) {
      if (x >= kBtnX(i) && x < kBtnX(i) + kBtnW) pressButton(i);
    }
  }
}

void pollTouch(uint32_t now) {
  if (cal::running()) {
    const bool touching = touch.touched();
    if (touching) {
      const TS_Point p = touch.getPoint();
      cal::press(p.x, p.y, now);
      lastTouchMs = now;
    }
    const cal::Result r = cal::tick(now, touching);
    if (r == cal::Result::Busy) return;
    tft.fillScreen(kBg);
    needFull = true;
    fingerDown = false;
    if (r == cal::Result::Done) toast("Touch calibrated and saved", kCyan);
    else if (r == cal::Result::Failed) toast("Taps didn't line up: kept the old calibration", kOrange);
    else toast("Calibration cancelled", kDim);
    return;
  }
  if (touch.touched()) {
    const TS_Point p = touch.getPoint();
    // Calibrated for landscape; portrait (rotation 0) turns the point:
    // its x runs along landscape's y backwards, its y along landscape's x.
    int16_t lx, ly;
    cal::toLandscape(p.x, p.y, lx, ly);
    const int16_t x = portrait() ? board::kScreenH - 1 - ly : lx;
    int16_t y = portrait() ? lx : ly;
    // Smooth a moving finger's y (resistive readings jitter a few px).
    if (fingerDown) y = (smoothY * 3 + y) / 4;
    smoothY = y;
    if (!fingerDown) {
      fingerDown = true;
      dragging = false;
      downMs = now;
      downY = dragY = y;
      LOGD("screen", "touch raw %d,%d -> %d,%d", p.x, p.y, x, y);
    }
    tapX = x;
    tapY = y;
    lastTouchMs = now;
    // A drag in a list scrolls it (finger up = further down).
    const bool list = tab == Tab::Wifi || tab == Tab::Bt || tab == Tab::Alerts ||
                      (tab == Tab::More && morePage == MorePage::Network);
    if (backlightOn && list && downY > kBarH && downY < kTabY) {
      if (!dragging && abs(y - downY) >= kDragStartPx) dragging = true;
      if (dragging && y != dragY) {
        // The list follows the finger pixel by pixel.
        const int dy = dragY - y;
        if (tab == Tab::Wifi) wifi_view::drag(dy);
        else if (tab == Tab::Bt) bt_view::drag(dy);
        else if (tab == Tab::Alerts) alerts_view::drag(dy);
        else net_view::drag(dy);
        dragY = y;
      }
    }
    return;
  }
  if (!fingerDown) return;
  if (now - lastTouchMs < kLiftMs) return;  // maybe just a dropout
  fingerDown = false;
  if (dragging) {  // slide to a whole row, free the row buffer
    if (tab == Tab::Wifi) wifi_view::settle();
    else if (tab == Tab::Bt) bt_view::settle();
    else if (tab == Tab::Alerts) alerts_view::settle();
    else if (tab == Tab::More) net_view::settle();
    return;
  }           // a scroll, not a tap
  if (now - downMs < 20) return;  // a blip, not a tap
  if (!backlightOn) {             // the first tap only wakes the screen
    backlight(true);
    return;
  }
  onTap(tapX, tapY);
}

}  // namespace

// --- Shared helpers (ui.h) -------------------------------------------------------

int16_t pill(int16_t xRight, int16_t y, const char* text, uint16_t color, bool filled, uint16_t bg) {
  const int16_t w = orbWidth(text, Font::S) + 12;
  const int16_t x = xRight - w;
  if (filled) {
    tft.fillRoundRect(x, y, w, kPillH, 7, color);
    orb(text, x + w / 2, y + kPillH / 2, Font::S, kTerm, color, MC_DATUM);
  } else {
    tft.fillRoundRect(x, y, w, kPillH, 7, bg);
    tft.drawRoundRect(x, y, w, kPillH, 7, mix(color, bg, 90));
    orb(text, x + w / 2, y + kPillH / 2, Font::S, color, bg, MC_DATUM);
  }
  return x;
}

void button(int16_t x, int16_t y, int16_t w, int16_t h, const char* label, bool active) {
  card(x, y, w, h, 7, active ? kCyan : kLine);
  const uint16_t mid = mix(rgb(0x22103a), rgb(0x140828), 128);
  orb(label, x + w / 2, y + h / 2 + 1, Font::S, active ? kCyan : kText, mid, MC_DATUM);
}

uint8_t barsOf(int8_t rssi) {
  if (rssi >= -55) return 4;
  if (rssi >= -65) return 3;
  if (rssi >= -75) return 2;
  if (rssi >= -85) return 1;
  return 0;
}

void signalBars(int16_t x, int16_t yBottom, int8_t rssi) {
  const uint8_t lit = barsOf(rssi);
  for (uint8_t i = 0; i < 4; ++i) {
    const int16_t h = 4 + 3 * i;
    tft.fillRect(x + i * 4, yBottom - h, 3, h, i < lit ? kCyan : kLine);
  }
}

void fitText(char* out, size_t outLen, const char* utf8, int16_t maxW, uint8_t font) {
  if (!outLen) return;
  size_t n = 0;
  for (const uint8_t* p = reinterpret_cast<const uint8_t*>(utf8); *p && n + 1 < outLen; ++p) {
    if (*p < 0x80) {
      out[n++] = (*p >= 0x20 && *p < 0x7f) ? static_cast<char>(*p) : '?';
    } else if (*p >= 0xC0) {
      out[n++] = '?';  // a multi-byte character: one '?'; its tail bytes are skipped
    }
  }
  out[n] = 0;
  if (tft.textWidth(out, font) <= maxW) return;
  while (n > 0) {
    out[--n] = 0;
    char tmp[48];
    snprintf(tmp, sizeof(tmp), "%s..", out);
    if (tft.textWidth(tmp, font) <= maxW || n == 0) {
      snprintf(out, outLen, "%s", tmp);
      return;
    }
  }
}

void send(const char* json) { bus::submit(kScreenClientId, json, strlen(json)); }

void begin() {
  ledcSetup(kBlChannel, 5000, 8);
  ledcAttachPin(board::kBacklightPin, kBlChannel);
  ledcWrite(kBlChannel, 0);  // dark until the splash is drawn

  tft.init();
  setLayout(config::screenPortrait());  // landscape: USB on the right
  inverted = config::screenInverted(board::kScreenInvertDefault);
  brightness = config::screenBrightness();
  offStep = config::screenTimeout();
  tft.invertDisplay(inverted);
  tft.fillScreen(kBg);

  // Splash: the mark (5 x 5 pixels, dead centre), wordmark, promise.
  const int16_t cell = 9, gap = 2, size = 5 * cell + 4 * gap;
  const int16_t mx = (kW - size) / 2, my = kH / 2 - 76;
  for (uint8_t r = 0; r < 5; ++r) {
    for (uint8_t c = 0; c < 5; ++c) {
      const bool dead = r == 2 && c == 2;
      tft.fillRect(mx + c * (cell + gap), my + r * (cell + gap), cell, cell, dead ? kBlack : kMagenta);
    }
  }
  orb("DEADPIXEL", kW / 2, kH / 2 + 18, Font::L, kMagenta, kBg, MC_DATUM);
  hGradient(kW / 2 - 100, kH / 2 + 36, 200, 2, kBg, kMagenta, kBg);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(kDim, kBg);
  tft.drawString(portrait() ? "only listens" : "only listens, and tells you what it hears", kW / 2, kH / 2 + 50, 1);
  tft.setTextDatum(TL_DATUM);
  backlight(true);

  touchSpi.begin(board::kTouchClk, board::kTouchMiso, board::kTouchMosi, board::kTouchCs);
  touch.begin(touchSpi);
  touch.setRotation(1);
  cal::begin();

  bus::addSink(onReply);
  // Also from the phone or serial, in case the screen is unreadable:
  //   screen.invert {on?: bool} -> {inverted}   (no "on" = just report)
  bus::registerCommand("screen.invert", "show the CYD screen's colours inverted {on}",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         if (params["on"].is<bool>()) {
                           setInverted(params["on"].as<bool>());
                           if (tab == Tab::More && morePage == MorePage::Screen && booted) drawInvertRow();
                         }
                         out["inverted"] = inverted;
                         return nullptr;
                       });
  //   screen.calibrate {reset?: true} -> {calibrating}   reset = board defaults
  bus::registerCommand("screen.calibrate", "calibrate the CYD touch (tap 4 crosses) {reset}",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         if (params["reset"] | false) cal::reset();
                         else if (booted && !cal::running()) {
                           backlight(true);
                           cal::start();
                         }
                         out["calibrating"] = cal::running();
                         return nullptr;
                       });
  //   screen.portrait {on?: bool} -> {portrait}   (a way back if touch is off)
  bus::registerCommand("screen.portrait", "show the CYD screen in portrait {on}",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         if (params["on"].is<bool>() && params["on"].as<bool>() != portrait()) {
                           config::setScreenPortrait(params["on"].as<bool>());
                           applyShape(params["on"].as<bool>());
                         }
                         out["portrait"] = portrait();
                         return nullptr;
                       });
  splashMs = millis();
  lastTouchMs = splashMs;
}

void update() {
  const uint32_t now = millis();
  if (!booted) {
    if (now - splashMs < kSplashMinMs) return;
    booted = true;
    needFull = true;
    LOGI("screen", "touchscreen ready");
  }

  if (now - lastPollMs >= kTouchPollMs) {
    lastPollMs = now;
    pollTouch(now);
  }
  if (cal::running()) return;  // the crosses own the whole screen

  if (backlightOn && kScreenOffMs[offStep] && now - lastTouchMs >= kScreenOffMs[offStep]) backlight(false);

  if (flashSteps && now - flashMs >= 150) {
    flashSteps--;
    flashMs = now;
    drawBar(shown, flashSteps % 2 == 1);
  }

  if (toastPending) {
    toastPending = false;
    drawToast();
    toastUntil = now + kToastMs;
  } else if (toastUntil && static_cast<int32_t>(now - toastUntil) >= 0) {
    toastUntil = 0;
    needTab = true;  // repaint what the toast covered
    lastRefreshMs = 0;
  }

  if (needFull || now - lastRefreshMs >= kRefreshMs) {
    lastRefreshMs = now;
    // While a toast shows, keep the tab's redraw for later so it isn't
    // painted over; the bar still updates.
    if (toastUntil && !needFull) {
      const Live l = sample();
      if (l.holder != shown.holder || l.armed != shown.armed || l.unread != shown.unread || l.demo != shown.demo)
        drawBar(l);
      if (l.unread > shown.unread && !backlightOn) backlight(true);
      shown.holder = l.holder;
      shown.armed = l.armed;
      shown.demo = l.demo;
      shown.unread = l.unread;
      return;
    }
    refresh();
  }
}

}  // namespace screen
