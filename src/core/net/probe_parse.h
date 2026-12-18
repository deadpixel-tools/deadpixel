// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// probe_parse.h: the reading half of the Network Check-up's "what does this
// open door say about itself?" step (docs/network-checkup.md, step 2 and
// the findings table). Pure code: no sockets, no Arduino, so the host unit
// tests feed it hand-made answers (test/common/test_probe_parse).
//
// Three kinds of answer are read here, all from devices on the user's own
// network, after the port check found the door open:
//   1. Banners. FTP, SSH and Telnet say a first line by themselves as soon
//      as you connect ("SSH-2.0-OpenSSH_8.4"). We only listen for it: the
//      board sends nothing on these connections.
//   2. Web pages (port 80 / 8080). One fixed "GET /" (no login, no form,
//      no cookie). We look for a login: a password box, a "Log in" title,
//      or the browser's own password pop-up (WWW-Authenticate). A login on
//      plain HTTP means the password crosses the network unencrypted.
//   3. Camera hints: words in a device's name, banner, page title or web
//      server that say "camera" (and an open video port, 554).
// Every read is bounds-checked: a cut-off or odd answer gives less, never a
// read past the buffer.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace probe {

// Ports whose service talks first (we listen for a banner), and web ports
// (we ask for the start page once).
bool talksFirst(uint16_t port);  // 21 FTP, 22 SSH, 23 Telnet
bool isWebPort(uint16_t port);   // 80, 8080 (plain HTTP)

// How long and how much, per open door.
constexpr uint32_t kBannerWaitMs = 1500;
constexpr uint32_t kPageWaitMs = 3000;
constexpr size_t kBannerBytes = 96;        // enough for one first line
constexpr size_t kPageMaxBytes = 8 * 1024;  // a login page's form is near the top
constexpr size_t kTextLen = 40;            // banner / title kept for the phone

// --- 1. Banners -------------------------------------------------------------------
// The first non-empty line of printable text in what the service said.
// Telnet option talk (0xFF ...) and other control bytes are skipped.
// False if there was no text.
bool bannerLine(const uint8_t* data, size_t len, char* out, size_t outLen);
// True once `data` holds a whole first line (text followed by a newline).
bool bannerComplete(const uint8_t* data, size_t len);
// The text carries a version number ("OpenSSH_8.4", "vsFTPd 3.0.3"):
// a digit, a dot, a digit.
bool hasVersion(const char* text);

// --- 2. Web pages, read in pieces --------------------------------------------------
class HttpScanner {
 public:
  void feed(const char* data, size_t len);
  // Nothing more worth reading: the headers are done and a password box was
  // seen, or the answer is a redirect / login pop-up (no page to read).
  bool enough() const;
  int status() const { return status_; }          // 200, 301, 401... 0 = not HTTP
  bool authPopup() const { return auth_; }        // WWW-Authenticate header
  bool toHttps() const { return https_; }         // redirect to an https:// address
  bool passwordBox() const { return password_; }  // <input type="password">
  const char* server() const { return server_; }  // "lighttpd/1.4.59"
  const char* title() const { return title_; }    // "Router Login"
  size_t bytes() const { return bytes_; }

 private:
  void headerLine();
  void bodyByte(char c);
  bool winEnds(const char* s) const;
  char line_[128] = "";
  size_t lineLen_ = 0;
  bool firstLine_ = true;
  bool inBody_ = false;
  int status_ = 0;
  bool auth_ = false;
  bool https_ = false;
  bool password_ = false;
  char server_[kTextLen] = "";
  char title_[kTextLen] = "";
  size_t titleLen_ = 0;
  uint8_t titleState_ = 0;  // 0 looking, 1 inside <title ...>, 2 reading, 3 done
  char win_[24] = "";       // the last bytes of the body, lower case
  size_t bytes_ = 0;
};

// --- 3. Findings --------------------------------------------------------------------
enum class Finding : uint8_t {
  None = 0,
  AdminHttp,  // a login page / pop-up over plain HTTP
  Camera,     // looks like a camera (and its video or web port is open)
  HttpsOnly,  // the plain page only sends you on to HTTPS (good)
  Version,    // the banner shows a version: check for updates
};

// "login", "log in", "sign in", "admin" in a page title.
bool loginTitle(const char* title);
// Camera words: "camera", "ipcam", "webcam", "nvr", "dvr", "onvif", or a
// camera maker's name. Case doesn't matter.
bool looksLikeCamera(const char* text);

// What a web page says: AdminHttp, HttpsOnly or None.
Finding webFinding(const HttpScanner& s);

const char* findingKey(Finding f);  // learn.json card, nullptr for None
// Severity (chk::Sev values: 1 info ... 4 high) the finding sets for its
// port. HttpsOnly lowers a plain web page to Info; the others never lower.
uint8_t findingSev(Finding f);

}  // namespace probe
