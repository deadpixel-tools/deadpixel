// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// storage_commands.h: saved-data and clock commands (Stage 8).
//
//   storage.info  where saved data goes and how much room is left:
//                 {medium, total_kb, used_kb, free_kb, data_kb, ready,
//                  caps: {history_kb, pcap_kb, reserve_kb},
//                  clock: {synced, epoch, tz_min}}
//   time.set      {epoch, tz_min} the phone's clock (seconds since 1970 UTC,
//                 minutes east of UTC). The phone sends it on every connect;
//                 the board has no clock battery (see core/wallclock.h).

#pragma once

namespace storage_commands {

void begin();

}  // namespace storage_commands
