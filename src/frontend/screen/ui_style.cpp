// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// ui_style.cpp: the CYD's synthwave look (see the "new look" board of the
// CYD screen mockup). Everything is drawn straight to the panel, no frame
// buffer:
//  - Orbitron as an anti-aliased "smooth font" from flash (fonts.h). The
//    font is loaded for each piece of text and unloaded straight after, so
//    the built-in fonts the rest of the screen uses keep working and only a
//    ~1 KB glyph table is ever in RAM, briefly.
//  - Gradients, one line at a time.
//  - Glow: the outline plus two rings in fading shades of its colour.
//  - Icons from lines, arcs and circles.

#include <Arduino.h>

#include "frontend/screen/fonts.h"
#include "frontend/screen/ui.h"

namespace screen {
namespace {

const uint8_t* fontData(Font f) {
  switch (f) {
    case Font::S: return kOrbS;
    case Font::M: return kOrbM;
    case Font::L: return kOrbL;
  }
  return kOrbS;
}

// Upper-case ASCII copy; anything the font lacks becomes '?'.
void caps(char* out, size_t len, const char* in) {
  size_t n = 0;
  for (const uint8_t* p = reinterpret_cast<const uint8_t*>(in); *p && n + 1 < len; ++p) {
    if (*p >= 0x80 && *p < 0xC0) continue;  // UTF-8 tail byte
    uint8_t c = *p;
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c < 0x20 || c > 0x5F) c = '?';
    out[n++] = static_cast<char>(c);
  }
  out[n] = 0;
}

uint16_t barAt(uint16_t x, uint16_t) { return barColorAt(x); }

}  // namespace

int16_t orb(const char* text, int16_t x, int16_t y, Font f, uint16_t fg, uint16_t bg, uint8_t datum) {
  char buf[48];
  caps(buf, sizeof(buf), text);
  tft.loadFont(fontData(f));
  tft.setTextDatum(datum);
  tft.setTextColor(fg, bg);
  const int16_t w = tft.drawString(buf, x, y);
  tft.unloadFont();
  tft.setTextDatum(TL_DATUM);
  return w;
}

int16_t orbOnBar(const char* text, int16_t x, int16_t y, Font f, uint16_t fg) {
  tft.setCallback(barAt);  // soft edges blend into the bar's gradient
  const int16_t w = orb(text, x, y, f, fg, kMagenta);
  tft.setCallback(nullptr);
  return w;
}

int16_t orbWidth(const char* text, Font f) {
  char buf[48];
  caps(buf, sizeof(buf), text);
  tft.loadFont(fontData(f));
  const int16_t w = tft.textWidth(buf);
  tft.unloadFont();
  return w;
}

uint16_t mix(uint16_t a, uint16_t b, uint8_t t) { return tft.alphaBlend(255 - t, a, b); }

void hGradient(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c0, uint16_t c1, uint16_t c2) {
  if (w <= 1) return;
  const bool three = c2 != c1;
  for (int16_t i = 0; i < w; ++i) {
    uint16_t c;
    if (!three) {
      c = mix(c0, c1, (i * 255) / (w - 1));
    } else if (i < w / 2) {
      c = mix(c0, c1, (i * 255) / (w / 2));
    } else {
      c = mix(c1, c2, ((i - w / 2) * 255) / (w - w / 2 - 1));
    }
    tft.drawFastVLine(x + i, y, h, c);
  }
}

void vGradient(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c0, uint16_t c1) {
  if (h <= 1) return;
  for (int16_t i = 0; i < h; ++i) tft.drawFastHLine(x, y + i, w, mix(c0, c1, (i * 255) / (h - 1)));
}

void glowBox(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) {
  // The rings sit inside the outline, so switching a glow off never leaves
  // anything behind outside the box.
  tft.drawRoundRect(x, y, w, h, r, color);
  tft.drawRoundRect(x + 1, y + 1, w - 2, h - 2, r - 1, mix(color, kBg, 120));
  tft.drawRoundRect(x + 2, y + 2, w - 4, h - 4, r - 2, mix(color, kBg, 200));
}

void card(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) {
  // A rounded gradient, one row at a time, each row inset at the corners.
  constexpr uint16_t kTop = rgb(0x22103a), kBottom = rgb(0x140828);
  for (int16_t i = 0; i < h; ++i) {
    int16_t inset = 0;
    const int16_t d = i < r ? r - i : (i >= h - r ? i - (h - r - 1) : 0);
    if (d > 0) inset = r - static_cast<int16_t>(sqrtf(static_cast<float>(r * r - d * d)));
    tft.drawFastHLine(x + inset, y + i, w - 2 * inset, mix(kTop, kBottom, (i * 255) / (h - 1)));
  }
  if (color == kLine) tft.drawRoundRect(x, y, w, h, r, kLine);
  else glowBox(x, y, w, h, r, color);
}

uint16_t barColorAt(int16_t x) {
  const int16_t kMid = kW * 9 / 20;  // 144 landscape
  if (x < kMid) return mix(kMagenta, kPurple, (x * 255) / kMid);
  return mix(kPurple, kRaised, ((x - kMid) * 255) / (kW - kMid));
}

void icon(Icon i, int16_t cx, int16_t cy, uint16_t c) {
  switch (i) {
    case Icon::Home:
      tft.drawLine(cx - 6, cy - 1, cx, cy - 6, c);
      tft.drawLine(cx, cy - 6, cx + 6, cy - 1, c);
      tft.drawRect(cx - 4, cy - 1, 9, 7, c);
      tft.drawFastVLine(cx, cy + 2, 4, c);
      break;
    case Icon::Wifi:
      tft.drawArc(cx, cy + 5, 11, 9, 135, 225, c, kBg, false);
      tft.drawArc(cx, cy + 5, 7, 5, 135, 225, c, kBg, false);
      tft.fillCircle(cx, cy + 4, 1, c);
      break;
    case Icon::Phone:
      tft.drawRoundRect(cx - 4, cy - 6, 9, 13, 2, c);
      tft.drawFastHLine(cx - 1, cy + 4, 3, c);
      break;
    case Icon::Bt:
      tft.drawLine(cx - 3, cy - 3, cx + 3, cy + 3, c);
      tft.drawLine(cx + 3, cy + 3, cx, cy + 6, c);
      tft.drawFastVLine(cx, cy - 6, 13, c);
      tft.drawLine(cx, cy - 6, cx + 3, cy - 3, c);
      tft.drawLine(cx + 3, cy - 3, cx - 3, cy + 3, c);
      break;
    case Icon::Alert:
      tft.drawTriangle(cx, cy - 6, cx - 6, cy + 5, cx + 6, cy + 5, c);
      tft.drawFastVLine(cx, cy - 2, 4, c);
      tft.drawPixel(cx, cy + 3, c);
      break;
    case Icon::More:
      for (int8_t k = -1; k <= 1; ++k) tft.fillCircle(cx + k * 5, cy, 1, c);
      break;
    case Icon::Stop:
      tft.fillRoundRect(cx - 4, cy - 4, 9, 9, 1, c);
      break;
    case Icon::Sun:
      tft.drawCircle(cx, cy, 3, c);
      tft.drawFastVLine(cx, cy - 7, 2, c);
      tft.drawFastVLine(cx, cy + 6, 2, c);
      tft.drawFastHLine(cx - 7, cy, 2, c);
      tft.drawFastHLine(cx + 6, cy, 2, c);
      tft.drawPixel(cx - 5, cy - 5, c);
      tft.drawPixel(cx + 5, cy - 5, c);
      tft.drawPixel(cx - 5, cy + 5, c);
      tft.drawPixel(cx + 5, cy + 5, c);
      break;
    case Icon::Clock:
      tft.drawCircle(cx, cy, 6, c);
      tft.drawFastVLine(cx, cy - 4, 4, c);
      tft.drawLine(cx, cy, cx + 3, cy + 2, c);
      break;
    case Icon::Screen:
      tft.drawRect(cx - 6, cy - 5, 13, 9, c);
      tft.drawFastHLine(cx - 3, cy + 6, 7, c);
      break;
    case Icon::Log:
      tft.drawFastHLine(cx - 5, cy - 4, 11, c);
      tft.drawFastHLine(cx - 5, cy, 11, c);
      tft.drawFastHLine(cx - 5, cy + 4, 7, c);
      break;
    case Icon::Chip:
      tft.drawRect(cx - 5, cy - 5, 11, 11, c);
      tft.fillRect(cx - 2, cy - 2, 5, 5, c);
      break;
    case Icon::Invert:
      tft.drawCircle(cx, cy, 6, c);
      for (int8_t dx = -5; dx <= 0; ++dx) {
        const int8_t dy = static_cast<int8_t>(sqrtf(36.0f - dx * dx));
        tft.drawFastVLine(cx + dx, cy - dy, 2 * dy + 1, c);
      }
      break;
    case Icon::Shield:
      tft.drawLine(cx - 5, cy - 4, cx, cy - 6, c);
      tft.drawLine(cx, cy - 6, cx + 5, cy - 4, c);
      tft.drawLine(cx - 5, cy - 4, cx - 4, cy + 2, c);
      tft.drawLine(cx + 5, cy - 4, cx + 4, cy + 2, c);
      tft.drawLine(cx - 4, cy + 2, cx, cy + 6, c);
      tft.drawLine(cx + 4, cy + 2, cx, cy + 6, c);
      break;
  }
}

}  // namespace screen
