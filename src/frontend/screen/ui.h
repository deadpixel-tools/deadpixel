// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// ui.h: shared pieces of the CYD screen UI (colours, layout, drawing helpers)
// for the files in frontend/screen/. Not used outside this folder.

#pragma once

#include <Arduino.h>
#include <TFT_eSPI.h>

#include "hal/board.h"

namespace screen {

// --- Colours: the UI kit's Synthwave tokens (docs/ui-kit/tokens.json) --------

// 0xRRGGBB -> the display's RGB565.
constexpr uint16_t rgb(uint32_t c) {
  return ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F);
}
constexpr uint16_t kBg      = rgb(0x0d0221);  // bg-deep
constexpr uint16_t kRaised  = rgb(0x1a0b2e);  // bg-raised: tiles, buttons
constexpr uint16_t kTerm    = rgb(0x07010f);  // bg-term: bars
constexpr uint16_t kLine    = rgb(0x2c1a4d);
constexpr uint16_t kText    = rgb(0xece6ff);
constexpr uint16_t kDim     = rgb(0xa99cc8);
constexpr uint16_t kFaint   = rgb(0x5d4e80);
constexpr uint16_t kMagenta = rgb(0xff2e97);
constexpr uint16_t kCyan    = rgb(0x00f0ff);
constexpr uint16_t kPurple  = rgb(0xb14aed);
constexpr uint16_t kOrange  = rgb(0xff8a3d);  // always "pay attention"
constexpr uint16_t kBlack   = 0x0000;         // the dead pixel

// --- Layout --------------------------------------------------------------------

// The screen's shape is a setting (landscape 320 x 240 or portrait 240 x 320),
// so the width, height and what follows from them are set at run time by
// setLayout(). Lay screens out from these, never from fixed widths.
extern int16_t kW, kH, kTabY;
constexpr int16_t kBarH = 20;              // top bar
constexpr int16_t kTabH = 34;              // tab bar
bool portrait();
void setLayout(bool portrait);             // sets the values; caller redraws

extern TFT_eSPI display;  // the panel
// Where drawing goes: the panel, or (while a list is dragged) a one-row
// buffer that is then copied to the panel. All drawing code says `tft`.
extern TFT_eSPI* canvas;
#define tft (*::screen::canvas)

// A rounded outline (or filled) label in font 1, right edge at xRight, on
// background bg. Returns its left edge, so labels can go right to left.
// A rounded chip with Orbitron text, right edge at xRight; returns its left
// edge. Filled: solid colour with dark text. Else outlined in a dim shade.
int16_t pill(int16_t xRight, int16_t y, const char* text, uint16_t color, bool filled, uint16_t bg = kTerm);
constexpr int16_t kPillH = 14;

// A finger-sized button; `active` draws it lit (cyan).
void button(int16_t x, int16_t y, int16_t w, int16_t h, const char* label, bool active);

// Four signal bars, bottom edge at yBottom, 15 px wide.
void signalBars(int16_t x, int16_t yBottom, int8_t rssi);
uint8_t barsOf(int8_t rssi);

// The built-in fonts are ASCII only. Copies a (valid UTF-8) name into out,
// one '?' per non-ASCII character, then cuts it with ".." to fit maxW pixels
// in `font`.
void fitText(char* out, size_t outLen, const char* utf8, int16_t maxW, uint8_t font);

// Sends a bus command as the screen; the reply shows as a toast if refused.
void send(const char* json);

// --- Style (ui_style.cpp): the synthwave look ----------------------------------
// Orbitron, anti-aliased, from flash (fonts.h). Capitals only: text is
// upper-cased; characters outside space..underscore are drawn as '?'.
enum class Font : uint8_t { S, M, L };  // 12 px labels, 15 px titles, 24 px numbers
// Draws text at (x, y) with the given datum (TL_DATUM, MC_DATUM, ...);
// `bg` is the colour behind it (for the soft edges). Returns its width.
int16_t orb(const char* text, int16_t x, int16_t y, Font f, uint16_t fg, uint16_t bg, uint8_t datum = TL_DATUM);
int16_t orbWidth(const char* text, Font f);
// The same, on the top bar (soft edges blend into its gradient).
int16_t orbOnBar(const char* text, int16_t x, int16_t y, Font f, uint16_t fg);
// Mix two colours: t = 0 gives a, 255 gives b.
uint16_t mix(uint16_t a, uint16_t b, uint8_t t);
// Left-to-right gradient through 2 or 3 colours (c2 = c1 for two).
void hGradient(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c0, uint16_t c1, uint16_t c2);
// Top-to-bottom gradient.
void vGradient(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c0, uint16_t c1);
// Neon glow: the outline in `color` plus two fading rings outside it.
void glowBox(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color);
// A raised card (vertical gradient), with a glow if `color` isn't kLine.
void card(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color);
// Small line icons, about 12 x 12, centred on (cx, cy).
enum class Icon : uint8_t { Home, Wifi, Phone, Bt, Alert, More, Stop, Sun, Clock, Screen, Log, Chip, Invert, Shield };
void icon(Icon i, int16_t cx, int16_t cy, uint16_t color);
// The top bar's gradient colour at x (for text drawn on it).
uint16_t barColorAt(int16_t x);

// --- Lists (WiFi, Bluetooth, Alerts; ui_list.cpp) ---------------------------
// A header row (title left, up/down arrows right), then kRows rows.
constexpr int16_t kHeadY = kBarH, kHeadH = 24;
constexpr int16_t kRowY = kHeadY + kHeadH, kRowH = 32;
extern uint8_t kRows;           // rows that fit: 5 landscape, 7 portrait
constexpr uint8_t kMaxRows = 7;
extern int16_t kArrowW, kUpX, kDownX;
// Lists refresh this often, and never while a finger is down (no rows
// jumping under a finger).
constexpr uint32_t kListMs = 1500;
void listHeader(const char* text, uint8_t top, uint8_t count);  // also draws the scroll bar
void scrollBar(uint8_t top, uint8_t count);

// Pixel-smooth dragging. A list position is a whole row `top` plus `frac`
// pixels (0..kRowH-1). paint(slot) draws the row for top + slot, via
// rowClear(); slots 0..kRows are painted (one extra for the partial row).
// The row buffer (kW x kRowH, 16-bit: ~20 KB) exists only while dragging.
bool dragList(uint8_t& top, uint8_t& frac, int dy, uint8_t count);  // true if it moved
bool smoothRows(void (*paint)(uint8_t slot), uint8_t frac);         // false = no RAM
void settleList(uint8_t& top, uint8_t& frac, uint8_t count, void (*paint)(uint8_t slot));
void smoothDone();  // free the row buffer
int8_t headerArrow(int16_t x, int16_t y);  // -1 up, +1 down, 0 neither
// A header band with just a title (menus).
void titleBand(const char* title);
// Clears row `slot` and draws its divider; returns its top edge.
int16_t rowClear(uint8_t slot);
// The row under y, or -1.
int8_t rowAt(int16_t y);
// A list's first-shown index after scrolling by n rows (count = list size).
uint8_t scrolled(uint8_t top, int n, uint8_t count);

// --- Details views ------------------------------------------------------------
constexpr int16_t kBackX = 6, kBackY = kBarH + 3, kBackW = 64, kBackH = 24;
constexpr int16_t kKvY = kBarH + 32, kKvH = 17, kValX = 112;
// Clears the content area, draws "< BACK" and the title (UTF-8, fitted).
void detailTop(const char* title, uint16_t color);
bool tapBack(int16_t x, int16_t y);
// One "label   value" line (font 2) at line i under the title.
void kv(uint8_t i, const char* label, const char* value, uint16_t color);
// Word-wrapped font 1 text (10 px lines); returns the lines used.
uint8_t wrapText(const char* utf8, int16_t x, int16_t y, int16_t maxW, uint8_t maxLines, uint16_t color);
// "12 s ago", "3 min ago", "2 h ago" (agoWord false: "12 s", "3 min").
void ageText(uint32_t ms, char* out, size_t len, bool agoWord = true);
void macText(const uint8_t* m, char out[18]);
// A row of n touch segments, `sel` highlighted.
void segments(int16_t x, int16_t y, int16_t w, int16_t h, const char* const* labels, uint8_t n, uint8_t sel);
int8_t segmentAt(int16_t x, int16_t segX, int16_t w, uint8_t n);  // -1 outside

// --- WiFi tab (wifi_view.cpp) ---------------------------------------------------

namespace wifi_view {
void open();                                  // tab opened: back to the list
void draw();                                  // paint the whole tab area
void refresh(uint32_t now, bool touching);    // redraw what changed
bool tap(int16_t x, int16_t y);               // true if it used the tap
void scroll(int rows);                        // drag: + = further down the list
void drag(int dy);   // finger moved dy px (+ = further down), pixel-smooth
void settle();       // finger lifted: slide to a whole row
}  // namespace wifi_view

// --- Bluetooth and Alerts tabs (bt_view.cpp, alerts_view.cpp): same shape -------

namespace bt_view {
void open();
void draw();
void refresh(uint32_t now, bool touching);
bool tap(int16_t x, int16_t y);
void scroll(int rows);
void drag(int dy);   // finger moved dy px (+ = further down), pixel-smooth
void settle();       // finger lifted: slide to a whole row
}  // namespace bt_view

namespace alerts_view {
void open();                                  // also marks every alert read
void draw();
void refresh(uint32_t now, bool touching);
bool tap(int16_t x, int16_t y);
void scroll(int rows);
void drag(int dy);   // finger moved dy px (+ = further down), pixel-smooth
void settle();       // finger lifted: slide to a whole row
}  // namespace alerts_view

// --- More > Network (net_view.cpp) ---------------------------------------------

namespace net_view {
void open();
void draw();
void refresh(uint32_t now, bool touching);
bool tap(int16_t x, int16_t y);  // true = BACK was tapped
void scroll(int rows);
void drag(int dy);   // finger moved dy px (+ = further down), pixel-smooth
void settle();       // finger lifted: slide to a whole row
}  // namespace net_view

// --- More > Network > JOIN NEW (join_view.cpp) ----------------------------------

namespace join_view {
void open();                                  // scans if the results are old
void draw();
void refresh(uint32_t now, bool touching);
int8_t tap(int16_t x, int16_t y);             // -1 back, 1 join sent, 0 stay
void close();                                 // wipes a half-typed password
void drag(int dy);
void settle();
void scroll(int rows);
}  // namespace join_view

// --- Touch calibration (calibrate.cpp) ---------------------------------------

namespace cal {
enum class Result : uint8_t { Busy, Done, Failed, Cancelled };
void begin();                                   // load saved numbers
void reset();                                   // back to the board's defaults
void toLandscape(uint16_t rx, uint16_t ry, int16_t& lx, int16_t& ly);
bool running();
void start();                                   // takes over the whole screen
void press(uint16_t rx, uint16_t ry, uint32_t now);
Result tick(uint32_t now, bool touching);       // call every touch poll
}  // namespace cal

// --- On-screen keyboard (keyboard.cpp) -----------------------------------------

namespace kb {
// Types into buf (len bytes incl. the 0). Secret text shows as dots.
void begin(const char* title, char* buf, size_t len, bool secret, const char* ok);
void draw();
void refresh(uint32_t now);
int8_t tap(int16_t x, int16_t y);  // -1 BACK, 1 OK, 0 typing
}  // namespace kb

}  // namespace screen
