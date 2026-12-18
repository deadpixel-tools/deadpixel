// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// oled.cpp: the 0.96" OLED status glance for the DevKit (env:devkit-oled).
// Implements the same screen::begin()/update() as the CYD's touchscreen UI,
// so main.cpp doesn't care which screen (if any) a board has.
//
// The phone stays the full tool. This screen only answers "what is the board
// doing right now?" in three pages, flipped with a short press of BOOT
// (holding BOOT 5 s still resets the hotspot password, see system_commands):
//
//   STATUS  radio mode, new alerts, hotspot name, phones joined, network signal
//   COUNTS  access points, WiFi clients, Bluetooth devices, each with a bar
//           showing how full its list is
//   BOARD   free RAM and largest free block (with bars), uptime, network
//
// Boot: the DeadPixel mark (5 x 5 pixels, the centre one dead) shows while
// setup() runs; once the board is ready a short animation plays (hex rain,
// the mark locks in cell by cell, the centre pixel glitches and dies, the
// wordmark tears in), echoing the phone's boot screen. About 2.5 s.
//
// Burn-in care: OLED pixels that stay lit for hours fade unevenly. After
// 3 idle minutes the screen dims; after 10 it shows only a single drifting
// "dead pixel". A BOOT tap (which then doesn't flip the page) or a new alert
// wakes it. "Idle" means no button and no new alert: counts that keep
// changing don't count as activity.
//
// A new monitor alert flashes the screen (colour inversion) and jumps to
// STATUS. Nothing here sends commands; the screen only reads the board's own
// tables (no JSON), like the CYD screen.
//
// Memory: U8g2's full-buffer mode keeps one copy of the screen in RAM,
// 128 x 64 pixels at 1 bit = 1 KB, and sends it over I2C when something
// changed (about 25 ms at 400 kHz). The animation adds ~60 bytes. Icons are
// drawn from lines and circles, so they cost no image data. The hotspot
// password is never drawn.

#include "frontend/screen/screen.h"

#include <Arduino.h>
#include <U8g2lib.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_heap_caps.h>
#include <esp_system.h>

#include <type_traits>

#include "core/log.h"
#include "core/net/station.h"
#include "core/radio.h"
#include "core/recon/ble_scanner.h"
#include "core/recon/demo.h"
#include "core/recon/devices.h"
#include "core/recon/monitor.h"
#include "hal/board.h"
#include "hal/boot_button.h"
#include "transport/wifi_ap.h"

namespace screen {
namespace {

// Picks the driver class for the chip named in the board profile. Both
// classes take the same constructor arguments, so the rest of the file is
// the same for either. (std::conditional<>::type, not conditional_t: this
// core compiles as C++11.)
using Oled = std::conditional<board::kOledSh1106, U8G2_SH1106_128X64_NONAME_F_HW_I2C,
                              U8G2_SSD1306_128X64_NONAME_F_HW_I2C>::type;
Oled oled(U8G2_R0, U8X8_PIN_NONE, board::kOledScl, board::kOledSda);

constexpr uint32_t kPollMs = 500;          // how often we look for changes
constexpr uint32_t kBoardPageMs = 2000;    // BOARD page numbers change all the time
constexpr uint32_t kFlashStepMs = 200;     // new-alert flash: 6 steps = 3 blinks
constexpr uint32_t kShortPressMinMs = 30;  // shorter is a bounce
constexpr uint32_t kShortPressMaxMs = 800; // longer is the start of a 5 s hold

constexpr uint32_t kDimAfterMs = 3UL * 60 * 1000;
constexpr uint32_t kSaverAfterMs = 10UL * 60 * 1000;
constexpr uint32_t kSaverStepMs = 400;     // drifting pixel moves 1 px per step
constexpr uint8_t kContrastNormal = 160;
constexpr uint8_t kContrastDim = 8;

enum class Page : uint8_t { Status, Counts, Board, Count };
Page page = Page::Status;

enum class Mode : uint8_t { Boot, Intro, Pages, Saver };
Mode mode = Mode::Boot;
bool present = false;  // an OLED answered on I2C at boot
bool dimmed = false;
uint32_t lastPollMs = 0, lastDrawMs = 0, lastActivityMs = 0;
bool dirty = true;

// New-alert flash.
uint16_t seenAlertId = 0;
uint8_t flashSteps = 0;
uint32_t lastFlashMs = 0;

// BOOT short press.
bool buttonDown = false;
uint32_t buttonHeldMs = 0;

// What the pages show; compared on every poll so we only redraw changes.
struct Live {
  radio::User holder = radio::User::None;
  bool armed = false;
  bool waiting = false;
  bool demo = false;
  bool joined = false;
  uint8_t bars = 0;  // joined network's signal, 0-4 (0 when not joined)
  uint16_t unread = 0;
  uint8_t phones = 0;
  uint8_t channel = 0;
  uint16_t aps = 0, clients = 0, bleDevices = 0;

  bool operator==(const Live& o) const {
    return holder == o.holder && armed == o.armed && waiting == o.waiting && demo == o.demo &&
           joined == o.joined && bars == o.bars && unread == o.unread && phones == o.phones &&
           channel == o.channel && aps == o.aps && clients == o.clients &&
           bleDevices == o.bleDevices;
  }
  bool operator!=(const Live& o) const { return !(*this == o); }
};
Live shown;

uint8_t signalBars(int8_t rssi) {
  if (rssi == 0) return 0;
  if (rssi >= -55) return 4;
  if (rssi >= -65) return 3;
  if (rssi >= -75) return 2;
  return 1;
}

Live sample() {
  Live l;
  l.holder = radio::holder();
  l.armed = monitor::armed();
  l.waiting = radio::waitingFor() != nullptr;
  l.demo = demo::enabled();
  l.joined = station::joined();
  // Only the bar count is kept, so small signal wobbles don't redraw.
  l.bars = l.joined ? signalBars(WiFi.RSSI()) : 0;
  l.unread = static_cast<uint16_t>(monitor::unreadCount());
  l.phones = wifi_ap::stationCount();
  l.channel = radio::homeChannel();
  size_t aps = 0, clients = 0;
  devices::counts(aps, clients);
  l.aps = aps;
  l.clients = clients;
  l.bleDevices = ble::deviceCount();
  return l;
}

const char* modeText(const Live& l) {
  switch (l.holder) {
    case radio::User::Listen:    return l.armed ? "MONITOR" : "LISTENING";
    case radio::User::Bluetooth: return "BT SCAN";
    case radio::User::Hunt:      return "HUNTING";
    case radio::User::Scan:      return "WIFI SCAN";
    case radio::User::Station:   return "ON NETWORK";
    case radio::User::None:      break;
  }
  if (l.armed && l.waiting) return "MON. WAITS";
  return "IDLE";
}

// --- Icons -------------------------------------------------------------------
// Drawn from primitives at (x, y) = top-left, about 9 x 9 px each.

void iconWifi(int x, int y) {
  const int cx = x + 5, cy = y + 8;
  oled.drawDisc(cx, cy, 1);
  oled.drawCircle(cx, cy, 3, U8G2_DRAW_UPPER_LEFT | U8G2_DRAW_UPPER_RIGHT);
  oled.drawCircle(cx, cy, 5, U8G2_DRAW_UPPER_LEFT | U8G2_DRAW_UPPER_RIGHT);
}

void iconBt(int x, int y) {
  // The Bluetooth rune: a spine with two arrow heads on the right.
  const int sx = x + 4;
  oled.drawLine(sx, y, sx, y + 8);
  oled.drawLine(sx, y, sx + 3, y + 2);
  oled.drawLine(sx + 3, y + 2, sx - 2, y + 6);
  oled.drawLine(sx, y + 8, sx + 3, y + 6);
  oled.drawLine(sx + 3, y + 6, sx - 2, y + 2);
}

void iconAlert(int x, int y) {
  oled.drawTriangle(x + 4, y, x, y + 8, x + 9, y + 8);
  oled.setDrawColor(0);
  oled.drawVLine(x + 4, y + 3, 3);
  oled.drawPixel(x + 4, y + 7);
  oled.setDrawColor(1);
}

void iconPhone(int x, int y) {
  oled.drawRFrame(x + 2, y, 6, 9, 1);
  oled.drawPixel(x + 4, y + 7);
}

void iconEye(int x, int y) {  // monitor / listening
  oled.drawCircle(x + 4, y + 4, 4, U8G2_DRAW_UPPER_LEFT | U8G2_DRAW_UPPER_RIGHT);
  oled.drawCircle(x + 4, y + 1, 4, U8G2_DRAW_LOWER_LEFT | U8G2_DRAW_LOWER_RIGHT);
  oled.drawDisc(x + 4, y + 3, 1);
}

void iconTarget(int x, int y) {  // Hunt
  oled.drawCircle(x + 4, y + 4, 4);
  oled.drawDisc(x + 4, y + 4, 1);
}

void iconIdle(int x, int y) {  // a dead pixel: an empty square
  oled.drawFrame(x + 1, y + 1, 7, 7);
}

void iconMode(const Live& l, int x, int y) {
  switch (l.holder) {
    case radio::User::Listen:    iconEye(x, y); return;
    case radio::User::Bluetooth: iconBt(x, y); return;
    case radio::User::Hunt:      iconTarget(x, y); return;
    case radio::User::Scan:
    case radio::User::Station:   iconWifi(x, y); return;
    case radio::User::None:      break;
  }
  iconIdle(x, y);
}

// Four rising bars, `n` of them filled (0 = all hollow).
void signal(int x, int y, uint8_t n) {
  for (uint8_t i = 0; i < 4; ++i) {
    const int h = 2 + i * 2, bx = x + i * 3, by = y + 8 - h;
    if (i < n) oled.drawBox(bx, by, 2, h);
    else oled.drawFrame(bx, by, 2, h);
  }
}

// A horizontal fill bar: value out of max.
void bar(int x, int y, int w, size_t value, size_t max) {
  oled.drawFrame(x, y, w, 4);
  const size_t inner = static_cast<size_t>(w - 2);
  const size_t fill = max ? (value >= max ? inner : value * inner / max) : 0;
  if (fill) oled.drawBox(x + 1, y + 1, fill, 2);
}

// --- Pages -------------------------------------------------------------------
// Fonts: 6x10 for text, 7x13 bold for headings, logisoso 16 px digits for
// the counts, 4x6 for the boot rain. Each font is a few KB of flash and
// nothing in RAM.

void drawHeader(const char* title) {
  oled.setDrawColor(1);
  oled.drawBox(0, 0, 128, 11);
  oled.setDrawColor(0);
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(2, 9, "DEADPIXEL");
  oled.drawStr(126 - oled.getStrWidth(title), 9, title);
  // Page dots: filled = this page.
  for (uint8_t i = 0; i < static_cast<uint8_t>(Page::Count); ++i) {
    const int x = 60 + i * 5;
    if (i == static_cast<uint8_t>(page)) oled.drawBox(x, 4, 3, 3);
    else oled.drawFrame(x, 4, 3, 3);
  }
  oled.setDrawColor(1);
}

void drawStatus(const Live& l) {
  drawHeader(l.demo ? "DEMO" : "STATUS");
  char buf[32];
  iconMode(l, 0, 15);
  oled.setFont(u8g2_font_7x13B_tf);
  oled.drawStr(13, 25, modeText(l));
  if (l.joined) signal(115, 16, l.bars);

  oled.setFont(u8g2_font_6x10_tf);
  if (l.unread) {
    iconAlert(0, 29);
    snprintf(buf, sizeof(buf), "%u new alert%s", l.unread, l.unread == 1 ? "" : "s");
  } else {
    oled.drawFrame(1, 30, 7, 7);  // calm: an empty box
    snprintf(buf, sizeof(buf), "No new alerts");
  }
  oled.drawStr(13, 38, buf);

  iconWifi(0, 41);
  snprintf(buf, sizeof(buf), "%.19s", wifi_ap::ssid().c_str());  // 19 x 6 px fits
  oled.drawStr(13, 51, buf);

  iconPhone(0, 54);
  snprintf(buf, sizeof(buf), "%u joined   ch %u", l.phones, l.channel);
  oled.drawStr(13, 63, buf);
}

void drawCount(int x, uint16_t n, size_t max, const char* label) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%u", n);
  oled.setFont(u8g2_font_logisoso16_tn);
  oled.drawStr(x + (40 - oled.getStrWidth(buf)) / 2, 42, buf);
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(x + (40 - oled.getStrWidth(label)) / 2, 54, label);
  bar(x + 2, 58, 36, n, max);
}

void drawCounts(const Live& l) {
  drawHeader(l.demo ? "DEMO" : "COUNTS");
  iconWifi(16, 14);
  iconPhone(59, 14);
  iconBt(102, 14);
  drawCount(0, l.aps, board::kMaxAps, "APs");
  drawCount(43, l.clients, board::kMaxClients, "CLIENTS");
  drawCount(86, l.bleDevices, board::kMaxBle, "BT");
}

void drawBoard(const Live& l) {
  drawHeader("BOARD");
  oled.setFont(u8g2_font_6x10_tf);
  char buf[32];
  const size_t freeKb = ESP.getFreeHeap() / 1024;
  const size_t blockKb = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024;
  // Bars are out of 100 KB: below ~20 KB (a fifth) the board is tight.
  snprintf(buf, sizeof(buf), "RAM %3u KB", static_cast<unsigned>(freeKb));
  oled.drawStr(0, 22, buf);
  bar(66, 15, 62, freeKb, 100);
  snprintf(buf, sizeof(buf), "BLK %3u KB", static_cast<unsigned>(blockKb));
  oled.drawStr(0, 34, buf);
  bar(66, 27, 62, blockKb, 100);
  const uint32_t mins = millis() / 60000;
  snprintf(buf, sizeof(buf), "Up  %lu:%02lu", static_cast<unsigned long>(mins / 60),
           static_cast<unsigned long>(mins % 60));
  oled.drawStr(0, 47, buf);
  iconWifi(0, 51);
  oled.drawStr(13, 61, l.joined ? "network joined" : "no network");
  if (l.joined) signal(115, 52, l.bars);
}

void drawPage(const Live& l) {
  oled.clearBuffer();
  switch (page) {
    case Page::Status: drawStatus(l); break;
    case Page::Counts: drawCounts(l); break;
    case Page::Board:  drawBoard(l); break;
    case Page::Count:  break;
  }
  oled.sendBuffer();
  shown = l;
  lastDrawMs = millis();
  dirty = false;
}

// --- Boot animation ----------------------------------------------------------
// The mark: 5 x 5 cells of 7 px with 1 px gaps (39 px), centred at the top.
constexpr int kCell = 7, kPitch = 8, kMarkX = (128 - 39) / 2, kMarkY = 1;
constexpr uint8_t kCentre = 12;  // cell index 2*5+2, the dead pixel

void drawCell(uint8_t i, int dx = 0) {
  oled.drawBox(kMarkX + (i % 5) * kPitch + dx, kMarkY + (i / 5) * kPitch, kCell, kCell);
}
void drawDeadCell() {
  oled.drawFrame(kMarkX + 2 * kPitch, kMarkY + 2 * kPitch, kCell, kCell);
}

// Timeline (ms after the board is ready):
//   0-2600  hex rain falls behind everything, thinning out after 1400
//   200-1000  the 24 live cells lock in, one every ~33 ms, in shuffled order
//   1000-1500 the centre cell glitches (jumps, blinks), then dies
//   1400-2000 the wordmark tears in (two halves offset, settling)
//   2600      pages
constexpr uint32_t kIntroMs = 2600;
constexpr uint32_t kIntroFrameMs = 50;
constexpr uint8_t kRainCols = 32;  // 4 px wide each

uint32_t introStartMs = 0, lastIntroFrameMs = 0;
uint8_t cellOrder[25];
uint8_t rainY[kRainCols];   // head row (in 6 px rows), 255 = idle column
uint8_t rainLen[kRainCols];

void startIntro() {
  for (uint8_t i = 0; i < 25; ++i) cellOrder[i] = i;
  for (uint8_t i = 24; i > 0; --i) {  // shuffle
    const uint8_t j = esp_random() % (i + 1);
    const uint8_t t = cellOrder[i];
    cellOrder[i] = cellOrder[j];
    cellOrder[j] = t;
  }
  for (uint8_t c = 0; c < kRainCols; ++c) {
    rainY[c] = esp_random() % 10;
    rainLen[c] = 2 + esp_random() % 4;
  }
  introStartMs = millis();
  lastIntroFrameMs = 0;
  mode = Mode::Intro;
}

void stepRain(uint32_t t) {
  static const char kHex[] = "0123456789ABCDEF";
  oled.setFont(u8g2_font_4x6_tr);
  char s[2] = {0, 0};
  for (uint8_t c = 0; c < kRainCols; ++c) {
    if (rainY[c] == 255) {
      // Idle column: restart now and then, less often as the rain ends.
      if (t < 1400 && esp_random() % 6 == 0) rainY[c] = 0;
      continue;
    }
    for (uint8_t k = 0; k < rainLen[c]; ++k) {
      const int row = static_cast<int>(rainY[c]) - k;
      if (row < 0 || row > 11) continue;
      s[0] = kHex[esp_random() & 15];
      oled.drawStr(c * 4, row * 6 + 6, s);
    }
    if (++rainY[c] > 11 + rainLen[c]) rainY[c] = 255;
  }
}

void drawIntroFrame(uint32_t t) {
  oled.clearBuffer();
  stepRain(t);
  // Clear a calm area behind the mark once it starts locking in.
  if (t >= 200) {
    oled.setDrawColor(0);
    oled.drawBox(kMarkX - 2, 0, 43, kMarkY + 41);
    oled.setDrawColor(1);
  }
  // Cells lock in.
  const uint32_t locked = t < 200 ? 0 : (t - 200) / 33 + 1;
  for (uint8_t k = 0; k < 25 && k < locked; ++k) {
    if (cellOrder[k] != kCentre) drawCell(cellOrder[k]);
  }
  // The centre pixel: alive until 1000, glitching until 1500, then dead.
  if (t >= 200 && t < 1000) drawCell(kCentre);
  else if (t >= 1000 && t < 1500) {
    if (esp_random() % 3) drawCell(kCentre, static_cast<int>(esp_random() % 5) - 2);
  } else if (t >= 1500) {
    drawDeadCell();
  }
  // Wordmark, torn into a top and bottom half that settle by 2000.
  if (t >= 1400) {
    oled.setDrawColor(0);
    oled.drawBox(0, 42, 128, 22);
    oled.setDrawColor(1);
    oled.setFont(u8g2_font_7x13B_tf);
    const int x = (128 - oled.getStrWidth("DEADPIXEL")) / 2;
    const int tear = t < 2000 ? static_cast<int>(esp_random() % 9) - 4 : 0;
    oled.setClipWindow(0, 42, 128, 48);
    oled.drawStr(x + tear, 54, "DEADPIXEL");
    oled.setClipWindow(0, 48, 128, 56);
    oled.drawStr(x - tear, 54, "DEADPIXEL");
    oled.setMaxClipWindow();
    if (t >= 2000) {
      oled.setFont(u8g2_font_6x10_tf);
      oled.drawStr((128 - oled.getStrWidth("passive recon")) / 2, 64, "passive recon");
    }
  }
  oled.sendBuffer();
}

// Shown while setup() runs (nothing calls update() yet): the whole mark,
// centre still alive.
void drawBootMark() {
  oled.clearBuffer();
  for (uint8_t i = 0; i < 25; ++i) drawCell(i);
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr((128 - oled.getStrWidth("booting")) / 2, 56, "booting");
  oled.sendBuffer();
}

// --- Screensaver -------------------------------------------------------------
int16_t saverX = 60, saverY = 30;
int8_t saverDx = 1, saverDy = 1;
uint32_t lastSaverMs = 0;

void stepSaver() {
  saverX += saverDx;
  saverY += saverDy;
  if (saverX <= 0 || saverX >= 128 - kCell) saverDx = -saverDx;
  if (saverY <= 0 || saverY >= 64 - kCell) saverDy = -saverDy;
  oled.clearBuffer();
  oled.drawFrame(saverX, saverY, kCell, kCell);  // the dead pixel, lit as an outline
  oled.sendBuffer();
}

void wake() {
  lastActivityMs = millis();
  if (dimmed) {
    oled.setContrast(kContrastNormal);
    dimmed = false;
  }
  if (mode == Mode::Saver) mode = Mode::Pages;
  dirty = true;
}

// --- Input -------------------------------------------------------------------

// A short press of BOOT (released within 0.8 s) shows the next page, or just
// wakes the screen if it was dimmed or saving. Longer holds belong to the
// hotspot-password reset and are ignored here.
void watchButton() {
  const uint32_t held = boot_button::update();
  if (held) {
    buttonDown = true;
    buttonHeldMs = held;
    return;
  }
  if (!buttonDown) return;
  buttonDown = false;
  if (buttonHeldMs < kShortPressMinMs || buttonHeldMs > kShortPressMaxMs) return;
  const bool asleep = dimmed || mode == Mode::Saver;
  wake();
  if (!asleep) {
    page = static_cast<Page>((static_cast<uint8_t>(page) + 1) % static_cast<uint8_t>(Page::Count));
  }
}

// A new alert (newest id changed) wakes the screen, blinks it 3 times and
// switches to STATUS, where the count is.
void watchAlerts() {
  const uint16_t id = monitor::newestId();
  if (id != seenAlertId) {
    seenAlertId = id;
    if (id != 0) {
      wake();
      flashSteps = 6;
      lastFlashMs = 0;
      page = Page::Status;
    }
  }
  if (flashSteps && millis() - lastFlashMs >= kFlashStepMs) {
    lastFlashMs = millis();
    --flashSteps;
    // 0xA7 = show inverted, 0xA6 = normal; the same on SSD1306 and SH1106.
    oled.sendF("c", (flashSteps % 2) ? 0xA7 : 0xA6);
  }
}

void watchIdle(uint32_t now) {
  const uint32_t idle = now - lastActivityMs;
  if (!dimmed && idle >= kDimAfterMs) {
    oled.setContrast(kContrastDim);
    dimmed = true;
  }
  if (mode == Mode::Pages && idle >= kSaverAfterMs) {
    mode = Mode::Saver;
    saverX = esp_random() % (128 - kCell);
    saverY = esp_random() % (64 - kCell);
    lastSaverMs = 0;
  }
}

bool probe(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

}  // namespace

void begin() {
  Wire.begin(static_cast<int>(board::kOledSda), static_cast<int>(board::kOledScl),
             static_cast<uint32_t>(400000));
  // Say what is on the bus, so a wiring or address problem shows in the log.
  present = probe(board::kOledAddr);
  if (!present) {
    char found[48] = "";
    size_t n = 0;
    for (uint8_t a = 0x08; a < 0x78 && n < sizeof(found) - 6; ++a)
      if (probe(a)) n += snprintf(found + n, sizeof(found) - n, " 0x%02X", a);
    LOGW("oled", "no OLED at 0x%02X (SDA %u, SCK %u); I2C devices found:%s", board::kOledAddr,
         static_cast<unsigned>(board::kOledSda), static_cast<unsigned>(board::kOledScl),
         n ? found : " none");
    return;
  }
  oled.setI2CAddress(board::kOledAddr * 2);  // U8g2 wants the 8-bit form
  oled.setBusClock(400000);
  oled.begin();
  oled.setContrast(kContrastNormal);
  drawBootMark();
  LOGI("oled", "OLED found at 0x%02X (%s)", board::kOledAddr,
       board::kOledSh1106 ? "SH1106" : "SSD1306");
}

void update() {
  if (!present) return;
  const uint32_t now = millis();

  if (mode == Mode::Boot) startIntro();  // first loop(): the board is ready
  if (mode == Mode::Intro) {
    const uint32_t t = now - introStartMs;
    if (t >= kIntroMs) {
      mode = Mode::Pages;
      seenAlertId = monitor::newestId();  // alerts from before boot don't flash
      lastActivityMs = now;
      dirty = true;
    } else {
      if (now - lastIntroFrameMs >= kIntroFrameMs) {
        lastIntroFrameMs = now;
        drawIntroFrame(t);
      }
      boot_button::update();  // keep its state fresh; presses during the intro do nothing
      return;
    }
  }

  watchButton();
  watchAlerts();
  watchIdle(now);

  if (mode == Mode::Saver) {
    if (now - lastSaverMs >= kSaverStepMs) {
      lastSaverMs = now;
      stepSaver();
    }
    return;
  }
  if (!dirty && now - lastPollMs < kPollMs) return;
  lastPollMs = now;
  const Live l = sample();
  if (dirty || l != shown || (page == Page::Board && now - lastDrawMs >= kBoardPageMs)) drawPage(l);
}

}  // namespace screen
