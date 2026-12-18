// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// history.h: session history on flash (Stage 8).
//
// Every network, WiFi client, Bluetooth device and alert the board heard gets
// a record with first / last seen, kept across restarts. One session = one
// power-up; each is a file /d/h/<number>.dph (format in hist_rec.h).
//
// Flash wear: nothing is written as things are heard. Every kSaveEveryMs
// (5 min) the records whose "last seen" moved on are written in one go, a
// record already in the file is overwritten in place, and a restart from the
// phone saves first. A power cut loses at most the last few minutes.
//
// Space: all sessions together stay under board::kHistoryBytes; when they
// grow past it, the oldest session file is deleted. Nothing is written while
// the file system would drop below board::kFsReserveBytes free.
//
// RAM: no lists of its own. Each table entry carries a 2-byte slot (where its
// record sits); writing builds one 64-byte record at a time.
//
// Demo mode writes nothing (its world is made up).
//
// Commands:
//   hist.status    {on, session, records, sessions, kb, next_save_s, saves,
//                   last_save_ms, full}
//   hist.sessions  {from} -> {sessions: [{id, start, tz_min, records, kb,
//                   current}], next}   newest first, 16 per page; start =
//                   epoch of power-up, 0 if the clock was never set
//   hist.read      {session, from} -> {records: [...], next}   16 per page
//                   (raw records, for checking; downloads: hist_export.h)
//   hist.peek      {format, kinds, since, new, session} -> {bytes, ms, head}
//                   runs an export like a download and returns its start
//   hist.save      save now
//   hist.clear     delete every saved session and start a new one

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace history {

constexpr uint32_t kSaveEveryMs = 5UL * 60UL * 1000UL;

void begin();

// Call from loop(): saves when it's time.
void update();

// Writes changed records now (also called before a requested restart).
// loop() only: it reads the device tables.
void saveNow();

// For exports (core/history/hist_export.h). Safe from the web server's task:
// they only list and name files.
bool enabled();
// Saved session ids, oldest first. Returns how many were written to `ids`.
size_t sessionIds(uint32_t* ids, size_t max);
void sessionPath(uint32_t id, char* out, size_t n);

}  // namespace history
