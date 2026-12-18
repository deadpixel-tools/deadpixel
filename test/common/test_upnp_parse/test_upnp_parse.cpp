// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// Network Check-up, UPnP read-only step: the parsers in
// core/net/upnp_parse.*. Hand-made router answers (invented addresses);
// cut-off and odd input must give less, never a crash or an over-read.
// Runs on the PC (pio test -e native) and on the board (pio test -e devicetest).

#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "core/net/upnp_parse.cpp"

namespace {

void test_url() {
  upnp::Url u;
  TEST_ASSERT_TRUE(upnp::parseUrl("http://192.168.7.1:5000/rootDesc.xml", 36, u));
  TEST_ASSERT_EQUAL_UINT32(0xC0A80701, u.ip);
  TEST_ASSERT_EQUAL_UINT16(5000, u.port);
  TEST_ASSERT_EQUAL_STRING("/rootDesc.xml", u.path);
  TEST_ASSERT_TRUE(upnp::parseUrl(" http://10.0.0.1 ", 17, u));
  TEST_ASSERT_EQUAL_UINT16(80, u.port);
  TEST_ASSERT_EQUAL_STRING("/", u.path);
  TEST_ASSERT_FALSE(upnp::parseUrl("https://10.0.0.1/", 17, u));
  TEST_ASSERT_FALSE(upnp::parseUrl("http://router.lan/x", 19, u));
  TEST_ASSERT_FALSE(upnp::parseUrl("http://10.0.0.256/", 18, u));
  TEST_ASSERT_FALSE(upnp::parseUrl("http://10.0.0.1:0/", 18, u));
  TEST_ASSERT_FALSE(upnp::parseUrl("http://10.0.0.1:99999/", 22, u));
  TEST_ASSERT_FALSE(upnp::parseUrl("http://10.0.0.1/a b", 19, u));
  TEST_ASSERT_FALSE(upnp::parseUrl("http://", 7, u));
}

void test_ssdp_location() {
  const char* msg =
      "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
      "Location: http://192.168.7.1:1900/igd.xml\r\nSERVER: Linux UPnP/1.1\r\n\r\n";
  upnp::Url u;
  TEST_ASSERT_TRUE(upnp::ssdpLocation(msg, strlen(msg), u));
  TEST_ASSERT_EQUAL_UINT16(1900, u.port);
  TEST_ASSERT_EQUAL_STRING("/igd.xml", u.path);
  const char* none = "HTTP/1.1 200 OK\r\nST: x\r\n\r\n";
  TEST_ASSERT_FALSE(upnp::ssdpLocation(none, strlen(none), u));
  // Cut off mid-header.
  TEST_ASSERT_FALSE(upnp::ssdpLocation(msg, 60, u));
}

const char* kDesc =
    "<?xml version=\"1.0\"?><root xmlns=\"urn:schemas-upnp-org:device-1-0\"><device>"
    "<deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType>"
    "<serviceList><service><serviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType>"
    "<controlURL>/ctl/L3F</controlURL></service></serviceList>"
    "<deviceList><device><deviceList><device><serviceList><service>\n"
    "  <serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>\n"
    "  <serviceId>urn:upnp-org:serviceId:WANIPConn1</serviceId>\n"
    "  <controlURL>/ctl/IPConn</controlURL>\n"
    "</service></serviceList></device></deviceList></device></deviceList></device></root>";

void test_desc_whole() {
  upnp::DescScanner d;
  d.feed(kDesc, strlen(kDesc));
  TEST_ASSERT_TRUE(d.found());
  TEST_ASSERT_EQUAL_STRING("/ctl/IPConn", d.controlUrl());
  TEST_ASSERT_EQUAL_STRING("urn:schemas-upnp-org:service:WANIPConnection:1", d.serviceType());
}

void test_desc_in_small_pieces() {
  // Every piece size from 1 to 40 bytes: tags and values cut anywhere.
  for (size_t step = 1; step <= 40; ++step) {
    upnp::DescScanner d;
    const size_t n = strlen(kDesc);
    for (size_t i = 0; i < n; i += step) d.feed(kDesc + i, (n - i) < step ? (n - i) : step);
    TEST_ASSERT_TRUE_MESSAGE(d.found(), "piece size");
    TEST_ASSERT_EQUAL_STRING("/ctl/IPConn", d.controlUrl());
  }
}

void test_desc_junk_and_ppp() {
  upnp::DescScanner d;
  char junk[600];
  memset(junk, 'x', sizeof(junk));  // long text with no tags at all
  d.feed(junk, sizeof(junk));
  const char* ppp = "<service><s:serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1</s:serviceType>"
                    "<s:controlURL>http://192.168.7.1:5000/ppp</s:controlURL></service>";
  d.feed(ppp, strlen(ppp));
  TEST_ASSERT_TRUE(d.found());
  TEST_ASSERT_EQUAL_STRING("http://192.168.7.1:5000/ppp", d.controlUrl());
  upnp::DescScanner none;
  none.feed(kDesc, 300);  // only the Layer3Forwarding service
  TEST_ASSERT_FALSE(none.found());
}

void test_control_url() {
  upnp::Url base;
  upnp::parseUrl("http://192.168.7.1:5000/rootDesc.xml", 36, base);
  upnp::Url u;
  TEST_ASSERT_TRUE(upnp::controlUrl("/ctl/IPConn", base, u));
  TEST_ASSERT_EQUAL_UINT16(5000, u.port);
  TEST_ASSERT_EQUAL_STRING("/ctl/IPConn", u.path);
  TEST_ASSERT_TRUE(upnp::controlUrl("upnp/control", base, u));
  TEST_ASSERT_EQUAL_STRING("/upnp/control", u.path);
  TEST_ASSERT_TRUE(upnp::controlUrl("http://192.168.7.1:49000/igdupnp/control/WANIPConn1", base, u));
  TEST_ASSERT_EQUAL_UINT16(49000, u.port);
  TEST_ASSERT_FALSE(upnp::controlUrl("/a b", base, u));
}

void test_entry() {
  const char* ok =
      "HTTP/1.1 200 OK\r\nCONTENT-TYPE: text/xml\r\n\r\n"
      "<s:Envelope><s:Body><u:GetGenericPortMappingEntryResponse xmlns:u=\"x\">"
      "<NewRemoteHost></NewRemoteHost><NewExternalPort>3389</NewExternalPort><NewProtocol>TCP</NewProtocol>"
      "<NewInternalPort>3389</NewInternalPort><NewInternalClient>192.168.7.20</NewInternalClient>"
      "<NewEnabled>1</NewEnabled><NewPortMappingDescription>Office PC</NewPortMappingDescription>"
      "<NewLeaseDuration>0</NewLeaseDuration></u:GetGenericPortMappingEntryResponse></s:Body></s:Envelope>";
  upnp::Mapping m;
  TEST_ASSERT_EQUAL(upnp::Answer::Entry, upnp::parseEntry(ok, strlen(ok), m));
  TEST_ASSERT_EQUAL_UINT16(3389, m.extPort);
  TEST_ASSERT_TRUE(m.tcp);
  TEST_ASSERT_EQUAL_UINT16(3389, m.intPort);
  TEST_ASSERT_EQUAL_UINT32(0xC0A80714, m.client);
  TEST_ASSERT_TRUE(m.enabled);
  TEST_ASSERT_TRUE(m.anyRemote);
  TEST_ASSERT_EQUAL_STRING("Office PC", m.desc);

  const char* fault =
      "HTTP/1.1 500 Internal Server Error\r\n\r\n<s:Envelope><s:Body><s:Fault><detail><UPnPError>"
      "<errorCode>713</errorCode><errorDescription>SpecifiedArrayIndexInvalid</errorDescription>"
      "</UPnPError></detail></s:Fault></s:Body></s:Envelope>";
  TEST_ASSERT_EQUAL(upnp::Answer::End, upnp::parseEntry(fault, strlen(fault), m));
  const char* denied = "HTTP/1.1 403 Forbidden\r\n\r\n";
  TEST_ASSERT_EQUAL(upnp::Answer::Refused, upnp::parseEntry(denied, strlen(denied), m));
  TEST_ASSERT_EQUAL(upnp::Answer::Garbled, upnp::parseEntry("hello", 5, m));
  // Every cut-off length of the good answer: no crash, never a wrong port.
  for (size_t n = 0; n < strlen(ok); ++n) {
    upnp::Mapping x;
    const upnp::Answer a = upnp::parseEntry(ok, n, x);
    if (a == upnp::Answer::Entry) TEST_ASSERT_TRUE(x.extPort == 3389 || x.extPort == 338 || x.extPort == 33 || x.extPort == 3);
  }
}

void test_entry_long_description_is_cut() {
  char big[400];
  snprintf(big, sizeof(big),
           "HTTP/1.1 200 OK\r\n\r\n<NewExternalPort>8080</NewExternalPort><NewProtocol>UDP</NewProtocol>"
           "<NewPortMappingDescription>%s</NewPortMappingDescription><NewEnabled>0</NewEnabled>",
           "abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnop");
  upnp::Mapping m;
  TEST_ASSERT_EQUAL(upnp::Answer::Entry, upnp::parseEntry(big, strlen(big), m));
  TEST_ASSERT_FALSE(m.tcp);
  TEST_ASSERT_FALSE(m.enabled);
  TEST_ASSERT_EQUAL_size_t(sizeof(m.desc) - 1, strlen(m.desc));
  TEST_ASSERT_EQUAL_UINT32(0, m.client);
}

}  // namespace

void setUp() {}
void tearDown() {}

int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_url);
  RUN_TEST(test_ssdp_location);
  RUN_TEST(test_desc_whole);
  RUN_TEST(test_desc_in_small_pieces);
  RUN_TEST(test_desc_junk_and_ppp);
  RUN_TEST(test_control_url);
  RUN_TEST(test_entry);
  RUN_TEST(test_entry_long_description_is_cut);
  return UNITY_END();
}

#ifdef ARDUINO
#include <Arduino.h>
void setup() {
  delay(2000);
  runAll();
}
void loop() {}
#else
int main() { return runAll(); }
#endif
