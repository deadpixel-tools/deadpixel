// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// board.h: picks this build's board profile (docs/boards.md).
//
// Each board has a small profile in src/hal/boards/<name>.h, chosen by the
// BOARD_* build flag in platformio.ini. A profile answers two kinds of
// question as constexpr values in namespace board:
//   - capabilities (kHasScreen, kHasClassicBt, kHas5GHz, kRadioTogether ...)
//   - sizes (kMaxAps, kMaxClients, kMaxBle, kFrameQueueBytes ...)
// plus its pins.
//
// Rule: feature code checks a capability, never a board name. Write
//   if (board::kHas5GHz) { ... }
// not "#if defined(BOARD_C5DUAL)". constexpr instead of #ifdef: the compiler
// still drops the unused branch, but both branches are always compiled, so a
// Base build can't quietly break code meant for a bigger board.
//
// The phone learns the same facts from the `caps` object in hello/sys.info
// (sysinfo::fillCaps).

#pragma once

#include <stddef.h>
#include <stdint.h>

#if (defined(BOARD_HEADLESS) + defined(BOARD_CYD28) + defined(BOARD_DEVKIT_OLED)) > 1
#error "Define only one BOARD_* flag (see platformio.ini)"
#endif

#if defined(BOARD_HEADLESS)
#include "hal/boards/headless.h"
#elif defined(BOARD_CYD28)
#include "hal/boards/cyd28.h"
#elif defined(BOARD_DEVKIT_OLED)
#include "hal/boards/devkit_oled.h"
#elif defined(DP_NATIVE_TEST)
// Host unit tests use the Base sizes, so they test what ships.
#include "hal/boards/headless.h"
#else
#error "No board selected: build with `pio run -e headless` or `-e cyd28`"
#endif

#ifndef DP_BOARD_NAME
#define DP_BOARD_NAME "unknown"
#endif
