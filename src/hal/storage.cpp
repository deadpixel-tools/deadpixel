// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "hal/storage.h"

#include <LittleFS.h>

#include "core/log.h"
#include "hal/board.h"

namespace storage {
namespace {
bool isMounted = false;
bool dataOk = false;

size_t sumDir(File dir, uint8_t depth) {
  size_t total = 0;
  if (!dir || !dir.isDirectory()) return 0;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    if (f.isDirectory()) {
      // Our data folder is at most two levels deep; the limit stops a damaged
      // file system from recursing forever.
      if (depth < 4) total += sumDir(f, depth + 1);
    } else {
      total += f.size();
    }
    f.close();
  }
  return total;
}
}  // namespace

bool begin() {
  // false = don't auto-format. If nothing was uploaded we'd rather say so
  // clearly than quietly create an empty file system.
  isMounted = LittleFS.begin(false);
  if (isMounted) {
    LOGI("fs", "LittleFS mounted: %u KB used of %u KB",
         static_cast<unsigned>(LittleFS.usedBytes() / 1024),
         static_cast<unsigned>(LittleFS.totalBytes() / 1024));
    dataOk = LittleFS.exists(kDataDir) || LittleFS.mkdir(kDataDir);
    if (!dataOk) LOGW("fs", "couldn't create %s: history and recordings are off", kDataDir);
  } else {
    LOGW("fs", "no LittleFS image: upload it with `pio run -t uploadfs`");
  }
  return isMounted;
}

bool mounted() { return isMounted; }

fs::FS& webFs() { return LittleFS; }

fs::FS& dataFs() { return LittleFS; }
const char* dataMedium() { return "flash"; }
bool dataReady() { return isMounted && dataOk; }

size_t totalBytes() { return isMounted ? LittleFS.totalBytes() : 0; }
size_t usedBytes() { return isMounted ? LittleFS.usedBytes() : 0; }
size_t freeBytes() {
  const size_t t = totalBytes(), u = usedBytes();
  return t > u ? t - u : 0;
}

size_t dirBytes(const char* dir) {
  if (!isMounted) return 0;
  return sumDir(LittleFS.open(dir), 0);
}

bool canWrite(size_t bytes) {
  if (!dataReady()) return false;
  const size_t f = freeBytes();
  return f > board::kFsReserveBytes && f - board::kFsReserveBytes >= bytes;
}

}  // namespace storage
