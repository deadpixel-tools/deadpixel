// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/storage_commands.h"

#include <Arduino.h>

#include "core/bus.h"
#include "core/log.h"
#include "core/wallclock.h"
#include "hal/board.h"
#include "hal/storage.h"

namespace storage_commands {
namespace {

void fillClock(JsonObject c) {
  c["synced"] = wallclock::synced();
  c["epoch"] = wallclock::epochAt(millis());
  c["tz_min"] = wallclock::tzMinutes();
}

}  // namespace

void begin() {
  bus::registerCommand(
      "storage.info", "Saved-data space and the board's clock",
      [](JsonVariantConst, JsonObject out) -> const char* {
        out["medium"] = storage::dataMedium();
        out["ready"] = storage::dataReady();
        out["total_kb"] = storage::totalBytes() / 1024;
        out["used_kb"] = storage::usedBytes() / 1024;
        out["free_kb"] = storage::freeBytes() / 1024;
        out["data_kb"] = storage::dirBytes(storage::kDataDir) / 1024;
        JsonObject caps = out["caps"].to<JsonObject>();
        caps["history_kb"] = board::kHistoryBytes / 1024;
        caps["pcap_kb"] = board::kPcapBytes / 1024;
        caps["reserve_kb"] = board::kFsReserveBytes / 1024;
        fillClock(out["clock"].to<JsonObject>());
        return nullptr;
      });

  bus::registerCommand(
      "time.set", "Set the board's clock from the phone {epoch, tz_min}",
      [](JsonVariantConst params, JsonObject out) -> const char* {
        const uint32_t epoch = params["epoch"] | 0UL;
        const int tz = params["tz_min"] | 0;
        const bool first = !wallclock::synced();
        if (!wallclock::set(epoch, static_cast<int16_t>(tz), millis())) {
          return "epoch out of range (phone clock wrong?)";
        }
        if (first) LOGI("clock", "time set from phone (UTC%+d min)", tz);
        fillClock(out);
        return nullptr;
      });
}

}  // namespace storage_commands
