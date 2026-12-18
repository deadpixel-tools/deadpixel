// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// Network Check-up, "what does the open door say?" step: the parsers in
// core/net/probe_parse.*. Hand-made banners and web answers (invented
// names); cut-off and odd input must give less, never a crash or an
// over-read. Runs on the PC (pio test -e native) and on the board.

#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "core/net/probe_parse.cpp"

namespace {

const uint8_t* u8(const char* s) { return reinterpret_cast<const uint8_t*>(s); }

void test_ports() {
  TEST_ASSERT_TRUE(probe::talksFirst(21));
  TEST_ASSERT_TRUE(probe::talksFirst(22));
  TEST_ASSERT_TRUE(probe::talksFirst(23));
  TEST_ASSERT_FALSE(probe::talksFirst(80));
  TEST_ASSERT_TRUE(probe::isWebPort(80));
  TEST_ASSERT_TRUE(probe::isWebPort(8080));
  TEST_ASSERT_FALSE(probe::isWebPort(443));
}

void test_banner_ssh() {
  const char* b = "SSH-2.0-OpenSSH_8.4p1 Debian-5\r\n";
  char out[probe::kTextLen];
  TEST_ASSERT_TRUE(probe::bannerComplete(u8(b), strlen(b)));
  TEST_ASSERT_TRUE(probe::bannerLine(u8(b), strlen(b), out, sizeof(out)));
  TEST_ASSERT_EQUAL_STRING("SSH-2.0-OpenSSH_8.4p1 Debian-5", out);
  TEST_ASSERT_TRUE(probe::hasVersion(out));
}

void test_banner_ftp_cut() {
  // Cut before the newline: text, but not complete yet.
  const char* b = "220 (vsFTPd 3.0.3)";
  char out[probe::kTextLen];
  TEST_ASSERT_FALSE(probe::bannerComplete(u8(b), strlen(b)));
  TEST_ASSERT_TRUE(probe::bannerLine(u8(b), strlen(b), out, sizeof(out)));
  TEST_ASSERT_EQUAL_STRING("220 (vsFTPd 3.0.3)", out);
  // Longer than the room: cut to fit.
  char small[8];
  TEST_ASSERT_TRUE(probe::bannerLine(u8(b), strlen(b), small, sizeof(small)));
  TEST_ASSERT_EQUAL_STRING("220 (vs", small);
}

void test_banner_telnet() {
  // Option talk first (IAC DO ECHO, IAC WILL SGA, a sub-negotiation), then
  // blank lines, then the prompt.
  const uint8_t b[] = {0xFF, 0xFD, 0x01, 0xFF, 0xFB, 0x03, 0xFF, 0xFA, 0x18, 0x01, 0xFF, 0xF0,
                       '\r', '\n', 'c', 'a', 'm', '1', ' ', 'l', 'o', 'g', 'i', 'n', ':', ' '};
  char out[probe::kTextLen];
  TEST_ASSERT_TRUE(probe::bannerLine(b, sizeof(b), out, sizeof(out)));
  TEST_ASSERT_EQUAL_STRING("cam1 login:", out);
  TEST_ASSERT_FALSE(probe::hasVersion(out));
  // Only option talk: no text.
  TEST_ASSERT_FALSE(probe::bannerLine(b, 6, out, sizeof(out)));
  TEST_ASSERT_EQUAL_STRING("", out);
  // An IAC cut in half at the end must not read past the buffer.
  const uint8_t cut[] = {'h', 'i', 0xFF};
  TEST_ASSERT_TRUE(probe::bannerLine(cut, sizeof(cut), out, sizeof(out)));
  TEST_ASSERT_EQUAL_STRING("hi", out);
  const uint8_t sub[] = {0xFF, 0xFA, 0x18, 0x01};
  TEST_ASSERT_FALSE(probe::bannerLine(sub, sizeof(sub), out, sizeof(out)));
}

void test_has_version() {
  TEST_ASSERT_TRUE(probe::hasVersion("lighttpd/1.4.59"));
  TEST_ASSERT_FALSE(probe::hasVersion("Microsoft FTP Service"));
  TEST_ASSERT_FALSE(probe::hasVersion("1."));
  TEST_ASSERT_FALSE(probe::hasVersion(""));
  TEST_ASSERT_FALSE(probe::hasVersion(nullptr));
}

void feedInPieces(probe::HttpScanner& s, const char* text, size_t piece) {
  const size_t n = strlen(text);
  for (size_t i = 0; i < n; i += piece) s.feed(text + i, (n - i) < piece ? (n - i) : piece);
}

const char* kLoginPage =
    "HTTP/1.1 200 OK\r\nServer: mini_httpd/1.30\r\nContent-Type: text/html\r\n\r\n"
    "<html><head><TITLE>\r\n  Home Router   Login </TITLE></head><body>"
    "<form><input name=u><INPUT TYPE=\"password\" name=p></form></body></html>";

void test_http_login_page() {
  const size_t pieces[] = {1, 3, 7, 64, 4096};
  for (size_t piece : pieces) {
    probe::HttpScanner s;
    feedInPieces(s, kLoginPage, piece);
    TEST_ASSERT_EQUAL_INT(200, s.status());
    TEST_ASSERT_EQUAL_STRING("mini_httpd/1.30", s.server());
    TEST_ASSERT_EQUAL_STRING("Home Router Login", s.title());
    TEST_ASSERT_TRUE(s.passwordBox());
    TEST_ASSERT_TRUE(s.enough());
    TEST_ASSERT_EQUAL(probe::Finding::AdminHttp, probe::webFinding(s));
  }
}

void test_http_popup_and_redirect() {
  probe::HttpScanner a;
  feedInPieces(a, "HTTP/1.0 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"x\"\r\n\r\n", 5);
  TEST_ASSERT_TRUE(a.authPopup());
  TEST_ASSERT_TRUE(a.enough());
  TEST_ASSERT_EQUAL(probe::Finding::AdminHttp, probe::webFinding(a));

  probe::HttpScanner r;
  feedInPieces(r, "HTTP/1.1 301 Moved\r\nlocation: HTTPS://192.168.7.1/\r\n\r\n", 4);
  TEST_ASSERT_TRUE(r.toHttps());
  TEST_ASSERT_EQUAL(probe::Finding::HttpsOnly, probe::webFinding(r));
  TEST_ASSERT_EQUAL_UINT8(1, probe::findingSev(probe::Finding::HttpsOnly));

  // A redirect to another plain page: nothing to say.
  probe::HttpScanner p;
  feedInPieces(p, "HTTP/1.1 302 Found\r\nLocation: /index.html\r\n\r\n", 9);
  TEST_ASSERT_EQUAL(probe::Finding::None, probe::webFinding(p));
}

void test_http_plain_and_garbage() {
  probe::HttpScanner s;
  feedInPieces(s, "HTTP/1.1 200 OK\r\n\r\n<html><title>Living room speaker</title>hello</html>", 6);
  TEST_ASSERT_FALSE(s.enough());  // a 200 page without a password box: keep reading
  TEST_ASSERT_EQUAL_STRING("Living room speaker", s.title());
  TEST_ASSERT_EQUAL(probe::Finding::None, probe::webFinding(s));

  probe::HttpScanner g;
  const uint8_t junk[] = {0x00, 0xFF, 'S', 'S', 'H', '\n', 0x80, '<'};
  g.feed(reinterpret_cast<const char*>(junk), sizeof(junk));
  TEST_ASSERT_EQUAL_INT(0, g.status());
  TEST_ASSERT_TRUE(g.enough());
  TEST_ASSERT_EQUAL(probe::Finding::None, probe::webFinding(g));

  // Very long header line and title: cut, no overflow.
  probe::HttpScanner l;
  char big[600];
  memset(big, 'a', sizeof(big));
  l.feed("HTTP/1.1 200 OK\r\nServer: ", 26);
  l.feed(big, sizeof(big));
  l.feed("\r\n\r\n<title>", 11);
  l.feed(big, sizeof(big));
  TEST_ASSERT_EQUAL_size_t(probe::kTextLen - 1, strlen(l.title()));
  TEST_ASSERT_TRUE(strlen(l.server()) < probe::kTextLen);
}

void test_login_title_and_camera() {
  TEST_ASSERT_TRUE(probe::loginTitle("Router Admin"));
  TEST_ASSERT_TRUE(probe::loginTitle("Please Sign In"));
  TEST_ASSERT_FALSE(probe::loginTitle("Living room speaker"));
  TEST_ASSERT_FALSE(probe::loginTitle(nullptr));
  TEST_ASSERT_TRUE(probe::looksLikeCamera("Front-Door IPCam"));
  TEST_ASSERT_TRUE(probe::looksLikeCamera("NVR web client"));
  TEST_ASSERT_TRUE(probe::looksLikeCamera("Network Camera"));
  TEST_ASSERT_FALSE(probe::looksLikeCamera("Office printer"));
  TEST_ASSERT_FALSE(probe::looksLikeCamera(""));
}

void test_finding_keys() {
  TEST_ASSERT_NULL(probe::findingKey(probe::Finding::None));
  TEST_ASSERT_EQUAL_STRING("chk_admin_http", probe::findingKey(probe::Finding::AdminHttp));
  TEST_ASSERT_EQUAL_STRING("chk_camera", probe::findingKey(probe::Finding::Camera));
  TEST_ASSERT_EQUAL_STRING("chk_http_https", probe::findingKey(probe::Finding::HttpsOnly));
  TEST_ASSERT_EQUAL_STRING("chk_banner_ver", probe::findingKey(probe::Finding::Version));
  TEST_ASSERT_EQUAL_UINT8(3, probe::findingSev(probe::Finding::AdminHttp));
}

}  // namespace

void setUp() {}
void tearDown() {}

int runTests() {
  UNITY_BEGIN();
  RUN_TEST(test_ports);
  RUN_TEST(test_banner_ssh);
  RUN_TEST(test_banner_ftp_cut);
  RUN_TEST(test_banner_telnet);
  RUN_TEST(test_has_version);
  RUN_TEST(test_http_login_page);
  RUN_TEST(test_http_popup_and_redirect);
  RUN_TEST(test_http_plain_and_garbage);
  RUN_TEST(test_login_title_and_camera);
  RUN_TEST(test_finding_keys);
  return UNITY_END();
}

#ifdef ARDUINO
#include <Arduino.h>
void setup() {
  delay(2000);
  runTests();
}
void loop() {}
#else
int main() { return runTests(); }
#endif
