// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// ui_list.cpp: drawing helpers shared by the CYD's list tabs (WiFi,
// Bluetooth, Alerts) and their details views. See ui.h.

#include <Arduino.h>

#include <new>

#include "frontend/screen/ui.h"

namespace screen {

int16_t kW = 320, kH = 240, kTabY = 240 - kTabH;
uint8_t kRows = 5;
int16_t kArrowW = 40, kUpX = 0, kDownX = 0;
namespace {
bool tall = false;
}  // namespace

bool portrait() { return tall; }

void setLayout(bool on) {
  tall = on;
  kW = on ? board::kScreenH : board::kScreenW;
  kH = on ? board::kScreenW : board::kScreenH;
  kTabY = kH - kTabH;
  kRows = min<int>((kTabY - kRowY) / kRowH, kMaxRows);
  kArrowW = on ? 30 : 40;
  kUpX = kW - 2 * kArrowW - 8;
  kDownX = kW - kArrowW - 4;
  tft.setRotation(on ? 0 : 1);
}
namespace {

void arrow(int16_t x, bool up, bool enabled) {
  const int16_t y = kHeadY + 3, w = kArrowW - 4, h = kHeadH - 6;
  tft.fillRoundRect(x, y, w, h, 5, kBg);
  tft.drawRoundRect(x, y, w, h, 5, enabled ? mix(kCyan, kBg, 60) : kLine);
  const uint16_t c = enabled ? kCyan : kFaint;
  const int16_t cx = x + w / 2, cy = y + h / 2;
  if (up) tft.fillTriangle(cx - 5, cy + 3, cx + 5, cy + 3, cx, cy - 3, c);
  else tft.fillTriangle(cx - 5, cy - 3, cx + 5, cy - 3, cx, cy + 3, c);
}

// The header's band: dark purple fading to the background, magenta line under.
void headBand(int16_t x1) {
  hGradient(0, kHeadY, x1, kHeadH - 1, kRaised, kBg, kBg);
  tft.drawFastHLine(0, kRowY - 1, kW, kMagenta);
}

}  // namespace

// --- Lists -----------------------------------------------------------------------------

// A thin bar on the right edge: where the five rows sit in the whole list.
void scrollBar(uint8_t top, uint8_t count) {
  const int16_t x = kW - 4, y0 = kRowY, h = kRows * kRowH;
  tft.fillRect(x, y0, 4, h, kBg);
  if (count <= kRows) return;
  tft.drawFastVLine(x + 1, y0 + 2, h - 4, kLine);
  const int16_t barH = max<int16_t>(16, h * kRows / count);
  const int16_t barY = y0 + (h - barH) * top / (count - kRows);
  tft.fillRoundRect(x, barY, 3, barH, 1, kCyan);
}

void listHeader(const char* text, uint8_t top, uint8_t count) {
  const bool canUp = top > 0, canDown = top + kRows < count;
  scrollBar(top, count);
  headBand(kUpX);
  // The count in magenta, the rest in white: "44 NETWORKS".
  char num[8] = "";
  size_t n = 0;
  while (text[n] >= '0' && text[n] <= '9' && n + 1 < sizeof(num)) {
    num[n] = text[n];
    ++n;
  }
  num[n] = 0;
  const int16_t mid = kHeadY + kHeadH / 2;
  int16_t x = 8;
  if (n) x += orb(num, x, mid, Font::M, kMagenta, kRaised, ML_DATUM) + 5;
  orb(text + n + (text[n] == ' ' ? 1 : 0), x, mid, Font::S, kText, mix(kRaised, kBg, 80), ML_DATUM);
  arrow(kUpX, true, canUp);
  arrow(kDownX, false, canDown);
}

int8_t headerArrow(int16_t x, int16_t y) {
  if (y < kHeadY || y >= kHeadY + kHeadH) return 0;
  if (x >= kUpX && x < kUpX + kArrowW) return -1;
  if (x >= kDownX) return 1;
  return 0;
}

int16_t rowClear(uint8_t slot) {
  const int16_t y = canvas == &display ? kRowY + slot * kRowH : 0;  // the row buffer: its own top
  tft.fillRect(0, y, kW - 4, kRowH - 1, kBg);  // the scroll bar keeps the last 4 px
  tft.drawFastHLine(8, y + kRowH - 1, kW - 16, kLine);
  return y;
}

int8_t rowAt(int16_t y) {
  if (y < kRowY || y >= kRowY + kRows * kRowH) return -1;
  return (y - kRowY) / kRowH;
}

uint8_t scrolled(uint8_t top, int n, uint8_t count) {
  if (count <= kRows) return 0;
  return constrain(static_cast<int>(top) + n, 0, count - kRows);
}

void titleBand(const char* title) {
  headBand(kW);
  orb(title, 8, kHeadY + kHeadH / 2, Font::M, kMagenta, kRaised, ML_DATUM);
}

// --- Details ------------------------------------------------------------------------------

void detailTop(const char* title, uint16_t color) {
  tft.fillRect(0, kBarH, kW, kTabY - kBarH, kBg);
  headBand(kW);
  // "< BACK": a glowing cyan chip.
  tft.fillRoundRect(kBackX, kBackY, kBackW, kBackH - 4, 6, kBg);
  glowBox(kBackX, kBackY, kBackW, kBackH - 4, 6, kCyan);
  orb("< BACK", kBackX + kBackW / 2, kBackY + (kBackH - 4) / 2, Font::S, kCyan, kBg, MC_DATUM);
  if (!title || !title[0]) return;
  char t[40];
  fitText(t, sizeof(t), title, kW - kBackW - 24, 2);
  tft.setTextColor(color);  // over the gradient band, no background box
  tft.drawString(t, kBackX + kBackW + 10, kBackY + 2, 2);
}

bool tapBack(int16_t x, int16_t y) { return x < kBackX + kBackW + 10 && y >= kBarH && y < kBackY + kBackH + 6; }

void kv(uint8_t i, const char* label, const char* value, uint16_t color) {
  const int16_t y = kKvY + i * kKvH;
  tft.fillRect(0, y, kW, kKvH, kBg);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(kDim, kBg);
  tft.drawString(label, 12, y, 2);
  tft.setTextColor(color, kBg);
  tft.drawString(value, kValX, y, 2);
}

uint8_t wrapText(const char* utf8, int16_t x, int16_t y, int16_t maxW, uint8_t maxLines, uint16_t color) {
  char text[160];
  fitText(text, sizeof(text), utf8, 32767, 1);  // ASCII only, no cut
  const size_t perLine = maxW / 6;                // font 1 is 6 px a character
  if (!perLine) return 0;
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(color, kBg);
  const char* p = text;
  uint8_t lines = 0;
  char line[64];
  while (*p && lines < maxLines) {
    while (*p == ' ') ++p;
    size_t n = strlen(p);
    if (n > perLine) {
      n = perLine;
      size_t cut = n;
      while (cut > 0 && p[cut] != ' ') --cut;  // break at the last space
      if (cut > 0) n = cut;
      if (lines + 1 == maxLines) {             // last line: say there's more
        n = min(perLine - 2, n);
        snprintf(line, sizeof(line), "%.*s..", static_cast<int>(n), p);
        tft.drawString(line, x, y + lines * 10, 1);
        return lines + 1;
      }
    }
    snprintf(line, sizeof(line), "%.*s", static_cast<int>(min(n, sizeof(line) - 1)), p);
    tft.drawString(line, x, y + lines * 10, 1);
    p += n;
    ++lines;
  }
  return lines;
}

void ageText(uint32_t ms, char* out, size_t len, bool agoWord) {
  const uint32_t s = ms / 1000;
  const char* ago = agoWord ? " ago" : "";
  if (s < 60) snprintf(out, len, "%lu s%s", static_cast<unsigned long>(s), ago);
  else if (s < 3600) snprintf(out, len, "%lu min%s", static_cast<unsigned long>(s / 60), ago);
  else snprintf(out, len, "%lu h%s", static_cast<unsigned long>(s / 3600), ago);
}

void macText(const uint8_t* m, char out[18]) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

void segments(int16_t x, int16_t y, int16_t w, int16_t h, const char* const* labels, uint8_t n, uint8_t sel) {
  const int16_t sw = w / n;
  for (uint8_t i = 0; i < n; ++i) {
    const int16_t sx = x + i * sw;
    const bool on = i == sel;
    tft.fillRoundRect(sx + 1, y, sw - 2, h, 7, on ? kCyan : kBg);
    if (!on) tft.drawRoundRect(sx + 1, y, sw - 2, h, 7, kLine);
    orb(labels[i], sx + sw / 2, y + h / 2, Font::S, on ? kTerm : kDim, on ? kCyan : kBg, MC_DATUM);
  }
}

int8_t segmentAt(int16_t x, int16_t segX, int16_t w, uint8_t n) {
  if (x < segX || x >= segX + w) return -1;
  return min<int>((x - segX) / (w / n), n - 1);
}

// --- Pixel-smooth dragging ------------------------------------------------------

namespace {
TFT_eSprite* rowBuf = nullptr;
}  // namespace

bool dragList(uint8_t& top, uint8_t& frac, int dy, uint8_t count) {
  const int32_t maxPx = count > kRows ? (count - kRows) * kRowH : 0;
  const int32_t was = top * kRowH + frac;
  const int32_t px = constrain(was + dy, 0, maxPx);
  if (px == was) return false;
  top = px / kRowH;
  frac = px % kRowH;
  return true;
}

bool smoothRows(void (*paint)(uint8_t slot), uint8_t frac) {
  if (!rowBuf) {
    rowBuf = new (std::nothrow) TFT_eSprite(&display);
    if (!rowBuf) return false;
    rowBuf->setColorDepth(16);
    if (!rowBuf->createSprite(kW - 4, kRowH)) {  // the scroll bar keeps the last 4 px
      delete rowBuf;
      rowBuf = nullptr;
      return false;
    }
  }
  display.setViewport(0, kRowY, kW - 4, kRows * kRowH, false);  // clip the partial rows
  for (uint8_t s = 0; s <= kRows; ++s) {
    canvas = rowBuf;
    paint(s);
    canvas = &display;
    rowBuf->pushSprite(0, kRowY + s * kRowH - frac);
  }
  display.resetViewport();
  return true;
}

void settleList(uint8_t& top, uint8_t& frac, uint8_t count, void (*paint)(uint8_t slot)) {
  // Slide to the nearer whole row, 8 px a frame.
  const bool down = frac >= kRowH / 2;
  while (frac) {
    const int step = down ? min<int>(8, kRowH - frac) : -min<int>(8, frac);
    if (!dragList(top, frac, step, count)) break;
    if (!smoothRows(paint, frac)) break;
  }
  frac = 0;
  smoothRows(paint, 0);
}

void smoothDone() {
  if (!rowBuf) return;
  rowBuf->deleteSprite();
  delete rowBuf;
  rowBuf = nullptr;
}

}  // namespace screen
