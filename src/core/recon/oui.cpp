// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/oui.h"

#include <FS.h>

#include "core/log.h"
#include "hal/storage.h"

namespace oui {
namespace {

constexpr const char* kPath = "/oui.bin";
constexpr size_t kHeaderSize = 12;
constexpr size_t kRecordSize = 6;

fs::File file;
uint32_t count = 0;
uint32_t namesOffset = 0;

uint32_t readU32(const uint8_t* p) {
  return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

void begin() {
  if (!storage::mounted()) return;
  file = storage::webFs().open(kPath, "r");
  if (!file) {
    LOGW("oui", "no %s: vendor names will be blank", kPath);
    return;
  }
  uint8_t h[kHeaderSize];
  if (file.read(h, sizeof(h)) != sizeof(h) || memcmp(h, "OUI1", 4) != 0) {
    LOGW("oui", "%s is not a valid vendor file", kPath);
    file.close();
    return;
  }
  count = readU32(h + 4);
  namesOffset = readU32(h + 8);
  LOGI("oui", "vendor list loaded: %lu manufacturers",
       static_cast<unsigned long>(count));
}

bool available() { return count > 0 && file; }

bool lookup(const uint8_t mac[6], char* out, size_t outLen) {
  if (outLen) out[0] = '\0';
  if (!available()) return false;

  const uint32_t key = (mac[0] << 16) | (mac[1] << 8) | mac[2];

  // Binary search over the fixed-size records, reading one at a time.
  int32_t lo = 0, hi = static_cast<int32_t>(count) - 1;
  uint8_t rec[kRecordSize];
  while (lo <= hi) {
    const int32_t mid = lo + (hi - lo) / 2;
    file.seek(kHeaderSize + static_cast<uint32_t>(mid) * kRecordSize);
    if (file.read(rec, kRecordSize) != kRecordSize) return false;
    const uint32_t k = (rec[0] << 16) | (rec[1] << 8) | rec[2];
    if (k == key) {
      const uint32_t off = rec[3] | (rec[4] << 8) | (rec[5] << 16);
      file.seek(namesOffset + off);
      size_t n = file.readBytesUntil('\0', out, outLen - 1);
      out[n] = '\0';
      return true;
    }
    if (k < key) lo = mid + 1; else hi = mid - 1;
  }
  return false;
}

}  // namespace oui
