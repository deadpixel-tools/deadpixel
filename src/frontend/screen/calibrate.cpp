// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// calibrate.cpp: touch calibration (More > Screen > CALIBRATE). The whole
// screen goes dark and shows a cross in each corner in turn; the user taps
// it, and the raw touch readings at the four crosses give the panel's
// edges. Works in either screen shape: each cross is turned back into
// landscape coordinates, which is what the touch numbers are kept in.
//
// The result is checked before it is kept (both axes must span most of the
// panel, and the four taps must line up); otherwise the old numbers stay.
// Saved in NVS as "scr_cal"; screen.calibrate {reset: true} goes back to the
// board's defaults.

#include <Arduino.h>

#include "core/config.h"
#include "frontend/screen/ui.h"

namespace screen {
namespace cal {
namespace {

constexpr int16_t kMargin = 20;          // crosses this far from the edges
constexpr uint32_t kGiveUpMs = 20000;    // no tap for this long: cancel
constexpr uint32_t kLiftMs = 80;
constexpr uint8_t kSkip = 2;             // first readings of a press settle
constexpr int32_t kMinSpan = 1500;       // raw units across the panel
constexpr int32_t kMaxMiss = 350;        // raw units a tap may sit off the line

int16_t edges[4] = {board::kTouchXMin, board::kTouchXMax, board::kTouchYMin, board::kTouchYMax};

bool running_ = false;
uint8_t step = 0;               // which cross, 0-3
int32_t sumX = 0, sumY = 0;
uint16_t samples = 0;
uint32_t lastPressMs = 0, startedMs = 0;
int32_t rawX[4], rawY[4];       // average reading at each cross
int16_t lxAt[4], lyAt[4];       // each cross in landscape coordinates

void target(uint8_t i, int16_t& x, int16_t& y) {
  x = (i % 2) ? kW - 1 - kMargin : kMargin;
  y = (i / 2) ? kH - 1 - kMargin : kMargin;
}

void cross(uint8_t i, uint16_t c) {
  int16_t x, y;
  target(i, x, y);
  tft.drawFastHLine(x - 12, y, 25, c);
  tft.drawFastVLine(x, y - 12, 25, c);
  tft.drawCircle(x, y, 6, c);
}

void drawStep() {
  tft.fillScreen(kBg);
  cross(step, kCyan);
  char buf[32];
  snprintf(buf, sizeof(buf), "TAP THE CROSS  %u / 4", step + 1);
  orb(buf, kW / 2, kH / 2 - 10, Font::S, kCyan, kBg, MC_DATUM);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(kDim, kBg);
  tft.drawString("Use a fingernail or stylus, right on the centre.", kW / 2, kH / 2 + 10, 1);
  tft.drawString("Wait 20 s to cancel.", kW / 2, kH / 2 + 24, 1);
  tft.setTextDatum(TL_DATUM);
}

// Fits raw = a + b * l through the four points; returns false if the
// points don't line up or barely move.
bool fit(const int32_t* raw, const int16_t* l, int16_t lMax, int16_t& at0, int16_t& atMax) {
  float ml = 0, mr = 0;
  for (uint8_t i = 0; i < 4; ++i) {
    ml += l[i];
    mr += raw[i];
  }
  ml /= 4;
  mr /= 4;
  float cov = 0, var = 0;
  for (uint8_t i = 0; i < 4; ++i) {
    cov += (l[i] - ml) * (raw[i] - mr);
    var += (l[i] - ml) * (l[i] - ml);
  }
  if (var <= 0) return false;
  const float b = cov / var, a = mr - b * ml;
  for (uint8_t i = 0; i < 4; ++i) {
    if (fabsf(raw[i] - (a + b * l[i])) > kMaxMiss) return false;
  }
  if (fabsf(b * lMax) < kMinSpan) return false;
  at0 = static_cast<int16_t>(a);
  atMax = static_cast<int16_t>(a + b * lMax);
  return true;
}

}  // namespace

void begin() {
  int16_t v[4];
  if (config::touchCalibration(v)) memcpy(edges, v, sizeof(edges));
}

void reset() {
  config::clearTouchCalibration();
  edges[0] = board::kTouchXMin;
  edges[1] = board::kTouchXMax;
  edges[2] = board::kTouchYMin;
  edges[3] = board::kTouchYMax;
}

void toLandscape(uint16_t rx, uint16_t ry, int16_t& lx, int16_t& ly) {
  lx = constrain(map(rx, edges[0], edges[1], 0, board::kScreenW - 1), 0, board::kScreenW - 1);
  ly = constrain(map(ry, edges[2], edges[3], 0, board::kScreenH - 1), 0, board::kScreenH - 1);
}

bool running() { return running_; }

void start() {
  running_ = true;
  step = 0;
  sumX = sumY = 0;
  samples = 0;
  startedMs = lastPressMs = millis();
  drawStep();
}

void press(uint16_t rx, uint16_t ry, uint32_t now) {
  lastPressMs = now;
  if (++samples <= kSkip) return;
  sumX += rx;
  sumY += ry;
}

Result tick(uint32_t now, bool touching) {
  if (!running_) return Result::Busy;
  if (touching) return Result::Busy;
  if (samples > kSkip && now - lastPressMs >= kLiftMs) {
    // A tap on this cross is complete.
    const uint16_t n = samples - kSkip;
    rawX[step] = sumX / n;
    rawY[step] = sumY / n;
    int16_t x, y;
    target(step, x, y);
    lxAt[step] = portrait() ? y : x;
    lyAt[step] = portrait() ? board::kScreenH - 1 - x : y;
    sumX = sumY = 0;
    samples = 0;
    startedMs = now;
    if (++step < 4) {
      drawStep();
      return Result::Busy;
    }
    running_ = false;
    int16_t v[4];
    if (!fit(rawX, lxAt, board::kScreenW - 1, v[0], v[1]) || !fit(rawY, lyAt, board::kScreenH - 1, v[2], v[3])) {
      return Result::Failed;
    }
    memcpy(edges, v, sizeof(edges));
    config::setTouchCalibration(v);
    return Result::Done;
  }
  if (samples <= kSkip) samples = 0;  // a blip: start this cross again
  if (now - startedMs >= kGiveUpMs) {
    running_ = false;
    return Result::Cancelled;
  }
  return Result::Busy;
}

}  // namespace cal
}  // namespace screen
