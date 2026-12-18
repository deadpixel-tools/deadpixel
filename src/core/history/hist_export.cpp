// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/history/hist_export.h"

#include <string.h>

#include "core/history/history.h"
#include "core/recon/monitor.h"
#include "core/version.h"
#include "hal/storage.h"

namespace hist {

Exporter::Exporter(Format fmt, const Filter& filter, uint32_t nowEpoch)
    : fmt_(fmt), filter_(filter), now_(nowEpoch) {
  idCount_ = history::sessionIds(ids_, sizeof(ids_) / sizeof(ids_[0]));
  if (filter_.session) {
    // Keep just that one, if it exists.
    size_t n = 0;
    for (size_t i = 0; i < idCount_; ++i)
      if (ids_[i] == filter_.session) ids_[n++] = ids_[i];
    idCount_ = n;
  }
}

void Exporter::closeFile() {
  if (fileOpen_) file_.close();
  fileOpen_ = false;
}

bool Exporter::openNext() {
  closeFile();
  while (idPos_ < idCount_) {
    session_ = ids_[idPos_++];
    char path[24];
    history::sessionPath(session_, path, sizeof(path));
    file_ = storage::dataFs().open(path, FILE_READ);
    if (!file_) continue;
    if (file_.read(reinterpret_cast<uint8_t*>(&hdr_), sizeof(hdr_)) != sizeof(hdr_) || !headerOk(hdr_)) {
      file_.close();
      continue;
    }
    if (filter_.timed() && !hdr_.epochMsAtBoot) {
      ++skipped_;  // no clock that session: can't tell if it's recent
      file_.close();
      continue;
    }
    fileOpen_ = true;
    return true;
  }
  return false;
}

bool Exporter::nextLine() {
  lineLen_ = linePos_ = 0;
  char* out = line_;
  const size_t cap = sizeof(line_);
  switch (phase_) {
    case Phase::Head:
      phase_ = Phase::Records;
      if (fmt_ == Format::Wigle) {
        lineLen_ = wigleHeader(DP_VERSION, out, cap);
      } else {
        lineLen_ = static_cast<size_t>(snprintf(
            out, cap,
            "{\"deadpixel\":\"history\",\"format\":1,\"version\":\"%s\",\"exported\":%lu,"
            "\"filter\":{\"kinds\":%u,\"last_after\":%lu,\"first_after\":%lu,\"session\":%lu},\n\"records\":[",
            DP_VERSION, static_cast<unsigned long>(now_), filter_.kinds,
            static_cast<unsigned long>(filter_.lastAfter), static_cast<unsigned long>(filter_.firstAfter),
            static_cast<unsigned long>(filter_.session)));
      }
      return true;

    case Phase::Records:
      for (;;) {
        if (!fileOpen_ && !openNext()) {
          closeFile();
          phase_ = fmt_ == Format::Json ? Phase::SessionsHead : Phase::Done;
          return nextLine();
        }
        Rec r;
        if (file_.read(reinterpret_cast<uint8_t*>(&r), sizeof(r)) != sizeof(r)) {
          closeFile();
          continue;
        }
        if (!r.kind || !passes(r, hdr_.epochMsAtBoot, filter_)) continue;
        if (fmt_ == Format::Wigle) {
          lineLen_ = recordWigle(r, hdr_.epochMsAtBoot, out, cap);
          if (!lineLen_) continue;
        } else {
          size_t pre = 0;
          if (written_) out[pre++] = ',';
          out[pre++] = '\n';
          const size_t n = recordJson(r, hdr_.epochMsAtBoot, session_, monitor::kindNameOf, out + pre, cap - pre);
          if (!n) continue;
          lineLen_ = pre + n;
        }
        ++written_;
        return true;
      }

    case Phase::SessionsHead:
      phase_ = Phase::Sessions;
      sessPos_ = 0;
      lineLen_ = static_cast<size_t>(snprintf(out, cap, "\n],\n\"sessions\":["));
      return true;

    case Phase::Sessions:
      // Each session's id, start time and time zone, so a reader can show
      // "since power-up" times for sessions without a clock.
      while (sessPos_ < idCount_) {
        const uint32_t id = ids_[sessPos_++];
        char path[24];
        history::sessionPath(id, path, sizeof(path));
        File f = storage::dataFs().open(path, FILE_READ);
        if (!f) continue;
        Header h;
        const bool ok = f.read(reinterpret_cast<uint8_t*>(&h), sizeof(h)) == sizeof(h) && headerOk(h);
        const size_t recs = f.size() > sizeof(h) ? (f.size() - sizeof(h)) / sizeof(Rec) : 0;
        f.close();
        if (!ok) continue;
        lineLen_ = static_cast<size_t>(snprintf(
            out, cap, "%s\n{\"id\":%lu,\"start\":%lu,\"tz_min\":%d,\"records\":%u}", sessWritten_++ ? "," : "",
            static_cast<unsigned long>(id), static_cast<unsigned long>(h.epochMsAtBoot / 1000), h.tzMin,
            static_cast<unsigned>(recs)));
        return true;
      }
      phase_ = Phase::Tail;
      return nextLine();

    case Phase::Tail:
      phase_ = Phase::Done;
      lineLen_ = static_cast<size_t>(snprintf(out, cap, "\n],\"count\":%lu,\"skipped_sessions\":%u}\n",
                                              static_cast<unsigned long>(written_), skipped_));
      return true;

    case Phase::Done:
    default:
      return false;
  }
}

size_t Exporter::fill(uint8_t* buf, size_t max) {
  size_t n = 0;
  while (n < max) {
    if (linePos_ >= lineLen_ && !nextLine()) break;
    const size_t take = (lineLen_ - linePos_) < (max - n) ? (lineLen_ - linePos_) : (max - n);
    memcpy(buf + n, line_ + linePos_, take);
    linePos_ += take;
    n += take;
  }
  if (!n) closeFile();
  return n;
}

}  // namespace hist
