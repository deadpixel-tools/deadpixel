// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// oui.h: MAC address -> manufacturer ("vendor/OUI fingerprinting").
//
// The first three bytes of a MAC address (the OUI) are assigned to a
// manufacturer by the IEEE. We keep the IEEE's public list as a compact,
// sorted file in LittleFS (/oui.bin, built by tools/gen_oui.py) and binary
// search it, so the list never has to fit in RAM.
//
// File format (all integers little-endian):
//   "OUI1"                 4-byte magic
//   uint32 count           number of records
//   uint32 namesOffset     where the name strings start
//   count x { uint8 oui[3] (sorted ascending), uint8 nameOffset[3] }
//   names: NUL-terminated strings, offsets relative to namesOffset

#pragma once

#include <stddef.h>
#include <stdint.h>

#define OUI_NAME_MAX 24

namespace oui {

// Opens /oui.bin if present. Safe to call when it isn't: lookups then
// return false.
void begin();

bool available();

// Writes the vendor name for `mac` into `out` (empty string if unknown).
// Returns true if found.
bool lookup(const uint8_t mac[6], char* out, size_t outLen);

// True for "locally administered" MACs: randomized/private addresses that
// phones and many devices use, which belong to no manufacturer.
inline bool isLocallyAdministered(const uint8_t mac[6]) {
  return (mac[0] & 0x02) != 0;
}

}  // namespace oui
