// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// storage.h: the file systems the firmware uses.
//
//  - webFs(): the phone UI, served from LittleFS in the ESP32's own flash.
//    Flashed separately from the firmware: PlatformIO "Upload Filesystem
//    Image" (pio run -t uploadfs).
//  - dataFs(): saved history and recordings (Stage 8), under kDataDir. Today
//    that's the same LittleFS; the CYD's microSD card will slot in here later,
//    so the rest of the code just asks for "where data goes".
//
// Uploading the file system image again (uploadfs) wipes the saved data too,
// because both live in the same flash area.

#pragma once

#include <FS.h>
#include <stddef.h>

namespace storage {

// Folder for saved data on dataFs(). Short: LittleFS names max 31 characters.
constexpr const char* kDataDir = "/d";

// Mounts the file system. Returns false if no image has been uploaded yet.
bool begin();

bool mounted();

fs::FS& webFs();

// Where history and recordings go, and a word for the phone ("flash", later
// "sd"). Only valid while dataReady().
fs::FS& dataFs();
const char* dataMedium();
bool dataReady();

size_t totalBytes();
size_t usedBytes();
size_t freeBytes();

// Bytes used by every file under `dir` (recursive).
size_t dirBytes(const char* dir);

// True if `bytes` more can be written and board::kFsReserveBytes still stays
// free. Every writer asks before writing.
bool canWrite(size_t bytes);

}  // namespace storage
