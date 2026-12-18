// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// hist_format.h: turns saved history records into export text (Stage 8).
//
// Two formats:
//  - JSON: one object per record, for the findings report and your own
//    scripts. Times are seconds since 1970 (UTC) when the board's clock was
//    set in that session, else only milliseconds since power-up.
//  - Wigle CSV (WigleWifi-1.4): the wardriving upload format. One row per
//    network or Bluetooth device. The board has no GPS yet, so the location
//    columns are left empty.
//
// Plus the export filters (kinds, last seen after, first seen after).
// Pure functions, no Arduino calls: unit-tested on the PC
// (test/common/test_hist_format).

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "core/history/hist_rec.h"

namespace hist {

// Kind bits for Filter::kinds.
enum : uint8_t { kWantAp = 1, kWantClient = 2, kWantBle = 4, kWantAlert = 8, kWantAll = 15 };

struct Filter {
  uint8_t kinds = kWantAll;
  uint32_t lastAfter = 0;   // epoch: only things last seen at or after this (0 = any)
  uint32_t firstAfter = 0;  // epoch: only things first seen at or after this ("new since")
  uint32_t session = 0;     // only this session (0 = all)
  bool timed() const { return lastAfter || firstAfter; }
};

// "ap,client" -> kWantAp | kWantClient. Unknown words are ignored; an empty
// or all-unknown list gives kWantAll.
uint8_t parseKinds(const char* list);

// Does record `r` of a session whose clock was `bootMs` (0 = never set) pass?
// With a time filter, records of a session without a clock never pass: their
// real time is unknown.
bool passes(const Rec& r, int64_t bootMs, const Filter& f);

// Seconds since 1970 for a record time, or 0 if the session had no clock.
uint32_t epochOf(uint32_t ms, int64_t bootMs);

// "2026-12-13 16:05:09" (UTC). `out` must hold 20 bytes.
void utcText(uint32_t epoch, char* out);

// Writes `in` as a JSON string with quotes, escaped. Returns bytes written
// (0 and out[0] = 0 if it doesn't fit).
size_t jsonString(const char* in, char* out, size_t cap);

// Writes `in` as one CSV field (quoted if needed, line breaks dropped).
size_t csvField(const char* in, char* out, size_t cap);  // also defuses =, +, -, @, tab at the start

// Wigle "AuthMode" for an access point's security bits, e.g.
// "[WPA2-PSK-CCMP][ESS]".
void wigleAuth(uint8_t sec, char* out, size_t cap);

// One record as a JSON object (no trailing comma). `alertName` turns an
// alert's kind number into its name. Returns bytes written, 0 if it doesn't fit.
size_t recordJson(const Rec& r, int64_t bootMs, uint32_t session,
                  const char* (*alertName)(uint8_t), char* out, size_t cap);

// The two header lines of a Wigle CSV file.
size_t wigleHeader(const char* version, char* out, size_t cap);

// One Wigle CSV row with line break, or 0 for records Wigle doesn't take
// (clients, alerts) or that don't fit.
size_t recordWigle(const Rec& r, int64_t bootMs, char* out, size_t cap);

}  // namespace hist
