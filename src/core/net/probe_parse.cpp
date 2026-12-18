// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/net/probe_parse.h"

#include <string.h>

namespace probe {
namespace {

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool printable(uint8_t c) { return c >= 0x20 && c < 0x7f; }

// Case-insensitive "does `text` contain `word`" (word given in lower case).
bool has(const char* text, const char* word) {
  if (!text || !word || !word[0]) return false;
  const size_t n = strlen(word);
  for (const char* p = text; *p; ++p) {
    size_t k = 0;
    while (k < n && p[k] && lower(p[k]) == word[k]) ++k;
    if (k == n) return true;
  }
  return false;
}

// Case-insensitive prefix: returns where the value starts, or nullptr.
const char* afterKey(const char* line, const char* key) {
  size_t k = 0;
  while (key[k]) {
    if (lower(line[k]) != key[k]) return nullptr;
    ++k;
  }
  const char* v = line + k;
  while (*v == ' ' || *v == '\t') ++v;
  return v;
}

// Printable copy, cut to fit, trailing spaces trimmed.
void copyText(char* out, size_t outLen, const char* in) {
  if (!outLen) return;
  size_t j = 0;
  for (const char* p = in; *p && j + 1 < outLen; ++p) {
    if (printable(static_cast<uint8_t>(*p))) out[j++] = *p;
  }
  while (j > 0 && out[j - 1] == ' ') --j;
  out[j] = '\0';
}

// Walks a banner: skips Telnet option talk and control bytes, copies the
// first non-empty line. `complete` = a newline came after some text.
size_t walkBanner(const uint8_t* d, size_t len, char* out, size_t outLen, bool& complete) {
  size_t j = 0;
  complete = false;
  size_t i = 0;
  while (i < len) {
    const uint8_t c = d[i];
    if (c == 0xFF) {  // Telnet IAC
      if (i + 1 >= len) break;
      const uint8_t cmd = d[i + 1];
      if (cmd == 0xFA) {  // sub-negotiation: skip to IAC SE
        size_t k = i + 2;
        while (k + 1 < len && !(d[k] == 0xFF && d[k + 1] == 0xF0)) ++k;
        i = k + 2;
      } else if (cmd >= 0xFB && cmd <= 0xFE) {  // WILL / WONT / DO / DONT + option
        i += 3;
      } else {
        i += 2;
      }
      continue;
    }
    if (c == '\n' || c == '\r') {
      if (j > 0) {
        complete = true;
        break;
      }
    } else if (printable(c)) {
      if (j + 1 < outLen) out[j++] = static_cast<char>(c);
    }
    ++i;
  }
  while (j > 0 && out[j - 1] == ' ') --j;
  out[j] = '\0';
  return j;
}

}  // namespace

bool talksFirst(uint16_t port) { return port == 21 || port == 22 || port == 23; }
bool isWebPort(uint16_t port) { return port == 80 || port == 8080; }

bool bannerLine(const uint8_t* data, size_t len, char* out, size_t outLen) {
  if (!out || outLen == 0) return false;
  out[0] = '\0';
  bool complete;
  return data && walkBanner(data, len, out, outLen, complete) > 0;
}

bool bannerComplete(const uint8_t* data, size_t len) {
  if (!data) return false;
  char tmp[2];
  bool complete;
  walkBanner(data, len, tmp, sizeof(tmp), complete);
  return complete;
}

bool hasVersion(const char* text) {
  if (!text) return false;
  for (const char* p = text; p[0] && p[1] && p[2]; ++p) {
    if (digit(p[0]) && p[1] == '.' && digit(p[2])) return true;
  }
  return false;
}

// --- HTTP ---------------------------------------------------------------------------

bool HttpScanner::winEnds(const char* s) const {
  const size_t n = strlen(s);
  const size_t w = strlen(win_);
  return n <= w && memcmp(win_ + w - n, s, n) == 0;
}

void HttpScanner::headerLine() {
  line_[lineLen_] = '\0';
  if (lineLen_ > 0 && line_[lineLen_ - 1] == '\r') line_[--lineLen_] = '\0';
  if (firstLine_) {
    firstLine_ = false;
    // "HTTP/1.1 200 OK"
    if (strncmp(line_, "HTTP/", 5) == 0) {
      const char* sp = strchr(line_, ' ');
      if (sp && digit(sp[1]) && digit(sp[2]) && digit(sp[3])) {
        status_ = (sp[1] - '0') * 100 + (sp[2] - '0') * 10 + (sp[3] - '0');
      }
    }
    if (status_ == 0) inBody_ = true;  // not HTTP: nothing more to learn
    return;
  }
  if (lineLen_ == 0) {
    inBody_ = true;
    return;
  }
  if (const char* v = afterKey(line_, "server:")) {
    copyText(server_, sizeof(server_), v);
  } else if (afterKey(line_, "www-authenticate:")) {
    auth_ = true;
  } else if (const char* loc = afterKey(line_, "location:")) {
    https_ = afterKey(loc, "https://") != nullptr;
  }
}

void HttpScanner::bodyByte(char c) {
  const char lc = lower(c);
  size_t w = strlen(win_);
  if (w + 1 >= sizeof(win_)) {
    memmove(win_, win_ + 1, w - 1);
    --w;
  }
  win_[w] = lc;
  win_[w + 1] = '\0';

  switch (titleState_) {
    case 0:
      if (winEnds("<title")) titleState_ = 1;
      break;
    case 1:
      if (c == '>') titleState_ = 2;
      break;
    case 2:
      if (c == '<') {
        while (titleLen_ > 0 && title_[titleLen_ - 1] == ' ') --titleLen_;
        title_[titleLen_] = '\0';
        titleState_ = 3;
      } else if (titleLen_ + 1 < sizeof(title_)) {
        const uint8_t u = static_cast<uint8_t>(c);
        const bool space = c == ' ' || c == '\t' || c == '\r' || c == '\n';
        if (space) {
          if (titleLen_ > 0 && title_[titleLen_ - 1] != ' ') title_[titleLen_++] = ' ';
        } else if (printable(u)) {
          title_[titleLen_++] = c;
        }
        title_[titleLen_] = '\0';
      }
      break;
    default:
      break;
  }
  if (!password_ && (winEnds("type=\"password") || winEnds("type='password") || winEnds("type=password"))) {
    password_ = true;
  }
}

void HttpScanner::feed(const char* data, size_t len) {
  if (!data) return;
  for (size_t i = 0; i < len; ++i) {
    const char c = data[i];
    ++bytes_;
    if (!inBody_) {
      if (c == '\n') {
        headerLine();
        lineLen_ = 0;
      } else if (lineLen_ + 1 < sizeof(line_)) {
        line_[lineLen_++] = c;
      }
      continue;
    }
    bodyByte(c);
  }
}

bool HttpScanner::enough() const {
  if (!inBody_) return false;
  return password_ || status_ < 200 || status_ >= 300;
}

bool loginTitle(const char* title) {
  return has(title, "login") || has(title, "log in") || has(title, "sign in") || has(title, "signin") ||
         has(title, "log on") || has(title, "admin") || has(title, "password");
}

bool looksLikeCamera(const char* text) {
  static const char* const kWords[] = {"camera", "ipcam", "ip cam", "webcam", "netcam", "nvr", "dvr",
                                       "onvif", "hikvision", "dahua", "reolink", "amcrest", "foscam",
                                       "wyze", "vivotek", "uniview", "lorex", "annke", "hipcam"};
  for (const char* w : kWords) {
    if (has(text, w)) return true;
  }
  return false;
}

Finding webFinding(const HttpScanner& s) {
  const int st = s.status();
  if (st == 0) return Finding::None;
  if ((st == 401 && s.authPopup()) || s.passwordBox() || (st >= 200 && st < 300 && loginTitle(s.title()))) {
    return Finding::AdminHttp;
  }
  if (s.toHttps() && st >= 300 && st < 400) return Finding::HttpsOnly;
  return Finding::None;
}

const char* findingKey(Finding f) {
  switch (f) {
    case Finding::AdminHttp: return "chk_admin_http";
    case Finding::Camera: return "chk_camera";
    case Finding::HttpsOnly: return "chk_http_https";
    case Finding::Version: return "chk_banner_ver";
    case Finding::None: break;
  }
  return nullptr;
}

uint8_t findingSev(Finding f) {
  switch (f) {
    case Finding::AdminHttp: return 3;  // medium
    case Finding::Camera: return 3;     // medium
    case Finding::HttpsOnly: return 1;  // info
    case Finding::Version: return 1;    // info
    case Finding::None: break;
  }
  return 0;
}

}  // namespace probe
