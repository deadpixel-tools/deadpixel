// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// hist_export.h: streams saved history out as a file download (Stage 8).
//
// The web server asks for the next few KB at a time (fill()), and the
// exporter reads one 64-byte record at a time from flash and turns it into
// text, so an export never holds more than one line in RAM (~0.6 KB plus the
// web server's own send buffer), however big the history is.
//
// Runs in the web server's task. It only reads files: the phone asks the
// board to save (hist.save) over the live link first, so the download
// includes the last few minutes.

#pragma once

#include <FS.h>
#include <stddef.h>
#include <stdint.h>

#include "core/history/hist_format.h"
#include "core/history/hist_rec.h"

namespace hist {

enum class Format : uint8_t { Json, Wigle };

class Exporter {
 public:
  Exporter(Format fmt, const Filter& filter, uint32_t nowEpoch);

  // Writes up to `max` bytes into `buf`; 0 = finished.
  size_t fill(uint8_t* buf, size_t max);

 private:
  bool nextLine();    // puts the next piece of text in line_; false = done
  bool openNext();    // opens the next session that can pass the filter
  void closeFile();

  Format fmt_;
  Filter filter_;
  uint32_t now_;
  uint32_t ids_[40];
  size_t idCount_ = 0;
  size_t idPos_ = 0;
  File file_;
  bool fileOpen_ = false;
  Header hdr_{};
  uint32_t session_ = 0;
  enum class Phase : uint8_t { Head, Records, SessionsHead, Sessions, Tail, Done } phase_ = Phase::Head;
  size_t sessPos_ = 0;
  uint16_t sessWritten_ = 0;  // session entries written (for commas)
  uint32_t written_ = 0;
  uint16_t skipped_ = 0;   // sessions left out: no clock but a time filter
  char line_[640];
  size_t lineLen_ = 0, linePos_ = 0;
};

}  // namespace hist
