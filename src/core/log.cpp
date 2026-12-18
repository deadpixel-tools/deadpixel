// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/log.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <stdarg.h>

#include "core/safe_text.h"

namespace dplog {
namespace {

constexpr size_t kCapacity = 40;  // lines kept for late-joining phones

Line ring[kCapacity];
uint32_t nextSeq = 1;
uint32_t floorSeq = 0;  // lines up to here are no longer handed out
SemaphoreHandle_t mutex = nullptr;

char levelLetter(Level l) {
  switch (l) {
    case Level::Debug: return 'D';
    case Level::Info:  return 'I';
    case Level::Warn:  return 'W';
    case Level::Error: return 'E';
  }
  return '?';
}

}  // namespace

void begin() {
  if (!mutex) mutex = xSemaphoreCreateMutex();
}

const char* levelName(Level l) {
  switch (l) {
    case Level::Debug: return "debug";
    case Level::Info:  return "info";
    case Level::Warn:  return "warn";
    case Level::Error: return "error";
  }
  return "info";
}

void write(Level level, const char* tag, const char* fmt, ...) {
  char text[sizeof(Line::text)];
  va_list args;
  va_start(args, fmt);
  vsnprintf(text, sizeof(text), fmt, args);
  va_end(args);
  // A long line can be cut mid-character; the phone's link breaks on that.
  safe_text::trimTail(text);

  const uint32_t now = millis();
  Serial.printf("[%6lu.%03lu] %c %s: %s\r\n",
                static_cast<unsigned long>(now / 1000),
                static_cast<unsigned long>(now % 1000), levelLetter(level),
                tag, text);

  if (!mutex) return;  // begin() not called yet: serial only
  xSemaphoreTake(mutex, portMAX_DELAY);
  Line& slot = ring[nextSeq % kCapacity];
  slot.seq = nextSeq++;
  slot.ms = now;
  slot.level = level;
  strlcpy(slot.tag, tag, sizeof(slot.tag));
  strlcpy(slot.text, text, sizeof(slot.text));
  xSemaphoreGive(mutex);
}

uint32_t forEachSince(uint32_t afterSeq,
                      const std::function<void(const Line&)>& fn) {
  if (!mutex) return afterSeq;
  xSemaphoreTake(mutex, portMAX_DELAY);
  const uint32_t newest = nextSeq - 1;
  // Only the last kCapacity lines still exist in the ring.
  uint32_t first = afterSeq + 1;
  if (newest >= kCapacity && first < newest - kCapacity + 1) {
    first = newest - kCapacity + 1;
  }
  if (first <= floorSeq) first = floorSeq + 1;
  for (uint32_t s = first; s <= newest; ++s) fn(ring[s % kCapacity]);
  xSemaphoreGive(mutex);
  return newest > afterSeq ? newest : afterSeq;
}

void startFresh() {
  if (!mutex) return;
  xSemaphoreTake(mutex, portMAX_DELAY);
  floorSeq = nextSeq - 1;
  xSemaphoreGive(mutex);
}

}  // namespace dplog
