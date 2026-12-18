// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// log.h: one logging call that goes to the serial port AND the phone.
//
//   LOGI("web", "client %u connected", id);
//
// Every line is printed to Serial straight away and kept in a small ring
// buffer. The main loop later forwards new lines to connected phones as
// "log" events, and a phone that connects late gets the recent history.
//
// Safe to call from any task (WiFi/web callbacks run on their own task),
// because the ring buffer is protected by a mutex.

#pragma once

#include <Arduino.h>

#include <functional>

namespace dplog {

enum class Level : uint8_t { Debug, Info, Warn, Error };

struct Line {
  uint32_t seq;   // increases by one per line; lets readers resume
  uint32_t ms;    // millis() when logged
  Level level;
  char tag[12];
  char text[128];
};

void begin();

void write(Level level, const char* tag, const char* fmt, ...)
    __attribute__((format(printf, 3, 4)));

// Calls fn for every buffered line with seq > afterSeq, oldest first, and
// returns the newest seq seen (or afterSeq if there was nothing new).
// Do NOT log from inside fn: the buffer is locked while it runs.
uint32_t forEachSince(uint32_t afterSeq,
                      const std::function<void(const Line&)>& fn);

const char* levelName(Level level);

// Forgets the history for phones: lines logged so far are no longer handed
// out (they still went to Serial). Demo mode uses this so the log on the
// phone never shows real network names from before it was switched on.
void startFresh();

}  // namespace dplog

#define LOGD(tag, ...) dplog::write(dplog::Level::Debug, tag, __VA_ARGS__)
#define LOGI(tag, ...) dplog::write(dplog::Level::Info, tag, __VA_ARGS__)
#define LOGW(tag, ...) dplog::write(dplog::Level::Warn, tag, __VA_ARGS__)
#define LOGE(tag, ...) dplog::write(dplog::Level::Error, tag, __VA_ARGS__)
