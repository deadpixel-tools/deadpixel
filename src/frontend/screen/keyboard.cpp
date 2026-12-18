// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// keyboard.cpp: the CYD's on-screen keyboard (passwords now, nicknames
// later). Four rows of ten 31 px keys under a text field; three layouts:
// letters (with shift), numbers + common symbols, and more symbols.
//
// Secret text (a password) shows as dots, with the last letter typed
// visible for a second so you can see what you hit; SHOW reveals it all.
// The text lives only in the caller's buffer, which the caller wipes.

#include <Arduino.h>

#include "frontend/screen/ui.h"

namespace screen {
namespace kb {
namespace {

constexpr int16_t kFieldY = kBarH + 28, kFieldH = 20;
constexpr int16_t kKeyY = kFieldY + kFieldH + 4, kGap = 3;
// Key size follows the screen shape: 31 x 30 landscape, 23 x 44 portrait.
#define kKeyW ((kW - 4) / 10)
#define kKeyH (min<int16_t>(44, (kTabY - kKeyY) / 4 - kGap))
constexpr uint32_t kPeekMs = 1000;

enum class Layout : uint8_t { Lower, Upper, Num, Sym };

// Ten keys a row for rows 0-2; row 2's ends are special keys (shift / layout
// switch on the left, backspace on the right), so its middle has 8.
const char* const kRows[4][3] = {
    {"qwertyuiop", "asdfghjkl'", "zxcvbnm."},   // Lower
    {"QWERTYUIOP", "ASDFGHJKL\"", "ZXCVBNM,"},  // Upper
    {"1234567890", "-/:;()$&@!", "?.,_'#%+"},   // Num
    {"[]{}<>^~`|", "\\=*+%_&@!?", ";:,.'\"/-"},  // Sym
};

char* text = nullptr;
size_t cap = 0;
bool secret = false;
bool shown = false;  // SHOW pressed
Layout layout = Layout::Lower;
const char* prompt = "";
const char* okLabel = "OK";
uint32_t peekUntil = 0;  // last letter visible until then
int8_t litR = -1, litC = -1;  // the key flashed by the last tap
uint32_t litUntil = 0;

const char* row(uint8_t r) { return kRows[static_cast<uint8_t>(layout)][r]; }

void key(int16_t x, int16_t y, int16_t w, const char* label, uint16_t color, bool lit) {
  tft.fillRoundRect(x + 1, y, w - 2, kKeyH, 4, lit ? kMagenta : kRaised);
  tft.drawRoundRect(x + 1, y, w - 2, kKeyH, 4, lit ? kMagenta : kLine);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(lit ? kTerm : color, lit ? kMagenta : kRaised);
  tft.drawString(label, x + w / 2, y + kKeyH / 2 + 1, 2);
  tft.setTextDatum(TL_DATUM);
}

int16_t rowY(uint8_t r) { return kKeyY + r * (kKeyH + kGap); }

void drawField() {
  tft.fillRect(0, kFieldY - 1, kW, kFieldH + 2, kBg);
  tft.fillRoundRect(8, kFieldY, kW - 16 - 54, kFieldH, 5, kTerm);
  glowBox(8, kFieldY, kW - 16 - 54, kFieldH, 5, kCyan);
  char vis[72];
  const size_t n = strlen(text);
  for (size_t i = 0; i < n && i + 1 < sizeof(vis); ++i) {
    const bool peek = i + 1 == n && millis() < peekUntil;
    vis[i] = (!secret || shown || peek) ? text[i] : '*';
  }
  vis[min(n, sizeof(vis) - 1)] = 0;
  // Show the end of a long entry.
  const int16_t maxW = kW - 16 - 54 - 14;
  const char* from = vis;
  tft.setTextColor(kText, kTerm);
  while (*from && tft.textWidth(from, 2) > maxW) ++from;
  tft.drawString(from, 14, kFieldY + 3, 2);
  const int16_t cx = 14 + tft.textWidth(from, 2) + 1;
  tft.drawFastVLine(cx, kFieldY + 4, kFieldH - 8, kCyan);
  if (secret) {
    tft.fillRoundRect(kW - 58, kFieldY, 50, kFieldH, 5, kBg);
    tft.drawRoundRect(kW - 58, kFieldY, 50, kFieldH, 5, shown ? kCyan : kLine);
    orb(shown ? "HIDE" : "SHOW", kW - 33, kFieldY + kFieldH / 2, Font::S, shown ? kCyan : kDim, kBg, MC_DATUM);
  }
}

// One letter key of rows 0-2 (index i within the row's letters).
void letterKey(uint8_t r, uint8_t i, bool lit) {
  const int16_t x0 = 2 + (r == 2 ? kKeyW : 0);
  const char s[2] = {row(r)[i], 0};
  key(x0 + i * kKeyW, rowY(r), kKeyW, s, kText, lit);
}

void drawKeys() {
  tft.fillRect(0, kKeyY, kW, kTabY - kKeyY, kBg);
  for (uint8_t r = 0; r < 3; ++r) {
    for (uint8_t c = 0; row(r)[c]; ++c) letterKey(r, c, false);
  }
  // Row 2 ends: shift / layout on the left, backspace on the right.
  const char* left = layout == Layout::Lower ? "^" : layout == Layout::Upper ? "^^" : layout == Layout::Num ? "#+=" : "123";
  key(2, rowY(2), kKeyW, left, kCyan, layout == Layout::Upper);
  key(2 + 9 * kKeyW, rowY(2), kKeyW, "<x", kOrange, false);
  // Bottom row: letters/numbers switch, space, OK.
  const bool letters = layout == Layout::Lower || layout == Layout::Upper;
  key(2, rowY(3), 2 * kKeyW, letters ? "123" : "abc", kCyan, false);
  key(2 + 2 * kKeyW, rowY(3), 5 * kKeyW, "space", kDim, false);
  const int16_t okX = 2 + 7 * kKeyW, okW = 3 * kKeyW;
  card(okX + 1, rowY(3), okW - 2, kKeyH, 5, kCyan);
  orb(okLabel, okX + okW / 2, rowY(3) + kKeyH / 2, Font::S, kCyan, mix(rgb(0x22103a), rgb(0x140828), 128), MC_DATUM);
}

void type(char c) {
  const size_t n = strlen(text);
  if (n + 1 >= cap) return;
  text[n] = c;
  text[n + 1] = 0;
  peekUntil = millis() + kPeekMs;
  drawField();
}

}  // namespace

void begin(const char* title, char* buf, size_t len, bool isSecret, const char* ok) {
  prompt = title;
  text = buf;
  cap = len;
  secret = isSecret;
  shown = false;
  okLabel = ok;
  layout = Layout::Lower;
  peekUntil = litUntil = 0;
}

void draw() {
  detailTop(prompt, kText);
  drawField();
  drawKeys();
}

void refresh(uint32_t now) {
  if (litUntil && now >= litUntil) {
    litUntil = 0;
    if (litR >= 0) letterKey(litR, litC, false);
  }
  if (peekUntil && now >= peekUntil) {
    peekUntil = 0;
    if (secret && !shown) drawField();  // hide the last letter again
  }
}

int8_t tap(int16_t x, int16_t y) {
  if (tapBack(x, y)) return -1;
  if (secret && y >= kFieldY && y < kFieldY + kFieldH && x >= kW - 60) {
    shown = !shown;
    drawField();
    return 0;
  }
  if (y < kKeyY || y >= rowY(3) + kKeyH) return 0;
  const uint8_t r = min<int>((y - kKeyY) / (kKeyH + kGap), 3);
  const int16_t col = constrain((x - 2) / kKeyW, 0, 9);
  if (r == 3) {
    if (col < 2) {
      layout = (layout == Layout::Lower || layout == Layout::Upper) ? Layout::Num : Layout::Lower;
      drawKeys();
    } else if (col < 7) {
      type(' ');
    } else {
      return 1;  // OK
    }
    return 0;
  }
  if (r == 2 && col == 0) {
    switch (layout) {
      case Layout::Lower: layout = Layout::Upper; break;
      case Layout::Upper: layout = Layout::Lower; break;
      case Layout::Num:   layout = Layout::Sym; break;
      case Layout::Sym:   layout = Layout::Num; break;
    }
    drawKeys();
    return 0;
  }
  if (r == 2 && col == 9) {
    const size_t n = strlen(text);
    if (n) text[n - 1] = 0;
    peekUntil = 0;
    drawField();
    return 0;
  }
  const char* keys = row(r);
  const int16_t i = r == 2 ? col - 1 : col;
  if (i < 0 || i >= static_cast<int16_t>(strlen(keys))) return 0;
  if (litUntil && litR >= 0) letterKey(litR, litC, false);
  letterKey(r, i, true);  // flash the key; refresh() puts it back
  litR = r;
  litC = i;
  litUntil = millis() + 150;
  type(keys[i]);
  return 0;
}

}  // namespace kb
}  // namespace screen
