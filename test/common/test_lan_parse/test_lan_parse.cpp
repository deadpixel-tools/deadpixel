// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// Stage 7: the passive LAN parser (core/net/lan_parse.*). Hand-made
// Ethernet frames for ARP, DHCP, mDNS, SSDP and NetBIOS, plus cut-short
// and random frames that must never crash it.
// Runs on the PC (pio test -e native) and on the board (pio test -e devicetest).

#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include <vector>

#include "core/net/lan_parse.cpp"

namespace {

using Bytes = std::vector<uint8_t>;

const uint8_t kPhone[6] = {0x3c, 0x22, 0xfb, 0x10, 0x20, 0x30};
const uint8_t kRouter[6] = {0x00, 0x11, 0x32, 0xaa, 0xbb, 0xcc};
const uint8_t kBcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
const uint8_t kMdnsMac[6] = {0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb};

void put16(Bytes& b, uint16_t v) { b.push_back(v >> 8); b.push_back(v & 0xff); }
void putN(Bytes& b, const uint8_t* p, size_t n) { b.insert(b.end(), p, p + n); }

Bytes eth(const uint8_t* dst, const uint8_t* src, uint16_t type) {
  Bytes b;
  putN(b, dst, 6);
  putN(b, src, 6);
  put16(b, type);
  return b;
}

// Ethernet + IPv4 + UDP around `payload`.
Bytes udp(const uint8_t* dst, const uint8_t* src, const uint8_t sip[4], const uint8_t dip[4],
          uint16_t sport, uint16_t dport, const Bytes& payload) {
  Bytes b = eth(dst, src, 0x0800);
  const uint16_t total = 20 + 8 + payload.size();
  const uint8_t ip[20] = {0x45, 0, uint8_t(total >> 8), uint8_t(total), 0, 0, 0, 0, 64, 17, 0, 0,
                          sip[0], sip[1], sip[2], sip[3], dip[0], dip[1], dip[2], dip[3]};
  putN(b, ip, 20);
  put16(b, sport);
  put16(b, dport);
  put16(b, 8 + payload.size());
  put16(b, 0);
  b.insert(b.end(), payload.begin(), payload.end());
  return b;
}

void assertIp(const lan::Sighting& s, uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  const uint8_t want[4] = {a, b, c, d};
  TEST_ASSERT_EQUAL_UINT8_ARRAY(want, s.ip, 4);
}

void test_arp_request_gives_sender_mac_and_ip() {
  Bytes f = eth(kBcast, kPhone, 0x0806);
  const uint8_t arp[28] = {0, 1, 8, 0, 6, 4, 0, 1,
                           0x3c, 0x22, 0xfb, 0x10, 0x20, 0x30, 192, 168, 1, 23,
                           0, 0, 0, 0, 0, 0, 192, 168, 1, 1};
  putN(f, arp, 28);
  lan::Sighting s;
  TEST_ASSERT_TRUE(lan::interesting(f.data(), f.size()));
  TEST_ASSERT_TRUE(lan::parseFrame(f.data(), f.size(), s));
  TEST_ASSERT_EQUAL_UINT8(lan::kArp, s.kind);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(kPhone, s.mac, 6);
  assertIp(s, 192, 168, 1, 23);
  TEST_ASSERT_FALSE(s.arpReply);
}

// The answer a device gives to the check-up's "who has 192.168.1.23?".
void test_arp_reply_is_marked_as_an_answer() {
  const uint8_t board[6] = {0x24, 0x0a, 0xc4, 0x01, 0x02, 0x03};
  Bytes f = eth(board, kPhone, 0x0806);
  const uint8_t arp[28] = {0, 1, 8, 0, 6, 4, 0, 2,
                           0x3c, 0x22, 0xfb, 0x10, 0x20, 0x30, 192, 168, 1, 23,
                           0x24, 0x0a, 0xc4, 0x01, 0x02, 0x03, 192, 168, 1, 40};
  putN(f, arp, 28);
  lan::Sighting s;
  TEST_ASSERT_TRUE(lan::parseFrame(f.data(), f.size(), s));
  TEST_ASSERT_EQUAL_UINT8(lan::kArp, s.kind);
  TEST_ASSERT_TRUE(s.arpReply);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(kPhone, s.mac, 6);
  assertIp(s, 192, 168, 1, 23);
}

Bytes dhcp(uint8_t op, const uint8_t* chaddr, const Bytes& options) {
  Bytes p(240, 0);
  p[0] = op;
  p[1] = 1;
  p[2] = 6;
  memcpy(&p[28], chaddr, 6);
  p[236] = 0x63; p[237] = 0x82; p[238] = 0x53; p[239] = 0x63;
  p.insert(p.end(), options.begin(), options.end());
  p.push_back(255);
  return p;
}

void test_dhcp_request_gives_name_vendor_class_and_requested_ip() {
  Bytes opt = {53, 1, 3, 50, 4, 192, 168, 1, 42, 12, 7, 'P', 'i', 'x', 'e', 'l', '-', '7',
               60, 15, 'a', 'n', 'd', 'r', 'o', 'i', 'd', '-', 'd', 'h', 'c', 'p', '-', '1', '4'};
  const uint8_t z[4] = {0, 0, 0, 0}, all[4] = {255, 255, 255, 255};
  Bytes f = udp(kBcast, kPhone, z, all, 68, 67, dhcp(1, kPhone, opt));
  lan::Sighting s;
  TEST_ASSERT_TRUE(lan::parseFrame(f.data(), f.size(), s));
  TEST_ASSERT_EQUAL_UINT8(lan::kDhcp, s.kind);
  TEST_ASSERT_FALSE(s.isServer);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(kPhone, s.mac, 6);
  TEST_ASSERT_EQUAL_STRING("Pixel-7", s.name);
  TEST_ASSERT_EQUAL_STRING("android-dhcp-14", s.info);
  assertIp(s, 192, 168, 1, 42);
}

void test_dhcp_offer_marks_the_server_and_router() {
  Bytes opt = {53, 1, 2, 3, 4, 192, 168, 1, 1};
  const uint8_t sip[4] = {192, 168, 1, 1}, all[4] = {255, 255, 255, 255};
  Bytes f = udp(kBcast, kRouter, sip, all, 67, 68, dhcp(2, kPhone, opt));
  lan::Sighting s;
  TEST_ASSERT_TRUE(lan::parseFrame(f.data(), f.size(), s));
  TEST_ASSERT_TRUE(s.isServer);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(kRouter, s.mac, 6);
  assertIp(s, 192, 168, 1, 1);
  const uint8_t gw[4] = {192, 168, 1, 1};
  TEST_ASSERT_EQUAL_UINT8_ARRAY(gw, s.router, 4);
}

void dnsName(Bytes& b, const char* dotted) {
  const char* p = dotted;
  while (*p) {
    const char* dot = strchr(p, '.');
    const size_t n = dot ? size_t(dot - p) : strlen(p);
    b.push_back(n);
    b.insert(b.end(), p, p + n);
    p += n;
    if (*p == '.') ++p;
  }
  b.push_back(0);
}

void test_mdns_answer_gives_host_name_and_service() {
  Bytes m = {0, 0, 0x84, 0, 0, 0, 0, 2, 0, 0, 0, 0};  // response, 2 answers
  // PTR _ipp._tcp.local -> office-printer._ipp._tcp.local
  dnsName(m, "_ipp._tcp.local");
  put16(m, 12); put16(m, 1); m.insert(m.end(), {0, 0, 0x11, 0x94});
  Bytes target;
  dnsName(target, "office-printer._ipp._tcp.local");
  put16(m, target.size());
  m.insert(m.end(), target.begin(), target.end());
  // A office-printer.local -> 192.168.1.50, name via a compression pointer
  // would be usual; spell it out here and test pointers separately.
  dnsName(m, "office-printer.local");
  put16(m, 1); put16(m, 0x8001); m.insert(m.end(), {0, 0, 0, 120});
  put16(m, 4); m.insert(m.end(), {192, 168, 1, 50});
  const uint8_t sip[4] = {192, 168, 1, 50}, dip[4] = {224, 0, 0, 251};
  Bytes f = udp(kMdnsMac, kRouter, sip, dip, 5353, 5353, m);
  lan::Sighting s;
  TEST_ASSERT_TRUE(lan::parseFrame(f.data(), f.size(), s));
  TEST_ASSERT_EQUAL_UINT8(lan::kMdns, s.kind);
  TEST_ASSERT_EQUAL_STRING("office-printer", s.name);
  TEST_ASSERT_EQUAL_STRING("_ipp._tcp", s.info);
  assertIp(s, 192, 168, 1, 50);
}

void test_mdns_pointer_loop_does_not_hang() {
  Bytes m = {0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0};
  m.push_back(0xc0); m.push_back(12);  // name points at itself
  put16(m, 1); put16(m, 1); m.insert(m.end(), {0, 0, 0, 1});
  put16(m, 4); m.insert(m.end(), {1, 2, 3, 4});
  const uint8_t sip[4] = {192, 168, 1, 9}, dip[4] = {224, 0, 0, 251};
  Bytes f = udp(kMdnsMac, kPhone, sip, dip, 5353, 5353, m);
  lan::Sighting s;
  lan::parseFrame(f.data(), f.size(), s);  // must simply return
  TEST_ASSERT_EQUAL_STRING("", s.name);
}

// The check-up's one-shot "which services are here?" question is answered
// straight to the board's own port (a unicast "legacy" mDNS answer): the
// service type sits in the PTR record's data, the host name in an A record.
void test_mdns_services_answer_to_the_board() {
  Bytes m = {0, 0, 0x84, 0, 0, 1, 0, 2, 0, 0, 0, 0};  // response, 1 question, 2 answers
  dnsName(m, "_services._dns-sd._udp.local");
  put16(m, 12); put16(m, 1);
  dnsName(m, "_services._dns-sd._udp.local");
  put16(m, 12); put16(m, 1); m.insert(m.end(), {0, 0, 0, 10});
  Bytes svc;
  dnsName(svc, "_googlecast._tcp.local");
  put16(m, svc.size());
  m.insert(m.end(), svc.begin(), svc.end());
  dnsName(m, "lounge-tv.local");
  put16(m, 1); put16(m, 1); m.insert(m.end(), {0, 0, 0, 10});
  put16(m, 4); m.insert(m.end(), {192, 168, 1, 60});
  const uint8_t sip[4] = {192, 168, 1, 60}, dip[4] = {192, 168, 1, 99};
  const uint8_t board[6] = {0x24, 0x0a, 0xc4, 0x01, 0x02, 0x03};
  Bytes f = udp(board, kPhone, sip, dip, 5353, 49152, m);
  TEST_ASSERT_TRUE(lan::interesting(f.data(), f.size()));
  lan::Sighting s;
  TEST_ASSERT_TRUE(lan::parseFrame(f.data(), f.size(), s));
  TEST_ASSERT_EQUAL_UINT8(lan::kMdns, s.kind);
  TEST_ASSERT_EQUAL_STRING("_googlecast._tcp", s.info);
  TEST_ASSERT_EQUAL_STRING("lounge-tv", s.name);
  assertIp(s, 192, 168, 1, 60);
}

// A direct answer with only the PTR record: the instance name becomes the
// device's name.
void test_mdns_instance_name_is_a_fallback_name() {
  Bytes m = {0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0};
  dnsName(m, "_googlecast._tcp.local");
  put16(m, 12); put16(m, 1); m.insert(m.end(), {0, 0, 0, 10});
  Bytes inst;
  dnsName(inst, "Lounge TV._googlecast._tcp.local");
  put16(m, inst.size());
  m.insert(m.end(), inst.begin(), inst.end());
  const uint8_t sip[4] = {192, 168, 1, 61}, dip[4] = {192, 168, 1, 99};
  const uint8_t board[6] = {0x24, 0x0a, 0xc4, 0x01, 0x02, 0x03};
  Bytes f = udp(board, kPhone, sip, dip, 5353, 49152, m);
  lan::Sighting s;
  TEST_ASSERT_TRUE(lan::parseFrame(f.data(), f.size(), s));
  TEST_ASSERT_EQUAL_STRING("Lounge TV", s.name);
  TEST_ASSERT_EQUAL_STRING("_googlecast._tcp", s.info);
}

void test_gateway_watch_flags_a_second_claimant() {
  const uint8_t gw[4] = {192, 168, 1, 1}, other[4] = {192, 168, 1, 7};
  lan::GatewayWatch w;
  w.reset(gw);
  TEST_ASSERT_FALSE(w.see(kRouter, gw));   // first claimant = the router
  TEST_ASSERT_FALSE(w.see(kRouter, gw));   // same again: fine
  TEST_ASSERT_FALSE(w.see(kPhone, other)); // someone else's own address: fine
  TEST_ASSERT_FALSE(w.changed());
  TEST_ASSERT_TRUE(w.see(kPhone, gw));     // a second MAC claims the router's address
  TEST_ASSERT_TRUE(w.changed());
  TEST_ASSERT_EQUAL_UINT8_ARRAY(kRouter, w.firstMac(), 6);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(kPhone, w.otherMac(), 6);
  TEST_ASSERT_EQUAL_UINT16(1, w.otherClaims());
  w.reset(gw);
  TEST_ASSERT_FALSE(w.changed());
  // Broadcast / empty MACs and an unknown router address are ignored.
  TEST_ASSERT_FALSE(w.see(kBcast, gw));
  const uint8_t none[4] = {0, 0, 0, 0};
  lan::GatewayWatch z;
  z.reset(none);
  TEST_ASSERT_FALSE(z.see(kRouter, none));
  TEST_ASSERT_FALSE(z.see(kPhone, none));
  TEST_ASSERT_FALSE(z.changed());
}

void test_two_addresses_needs_both_recent() {
  const uint8_t a[4] = {192, 168, 1, 20}, b[4] = {192, 168, 1, 21}, z[4] = {0, 0, 0, 0};
  TEST_ASSERT_TRUE(lan::twoAddresses(a, 1000, b, 5000));
  TEST_ASSERT_FALSE(lan::twoAddresses(a, 1000, a, 5000));            // same address
  TEST_ASSERT_FALSE(lan::twoAddresses(a, 1000, b, 1000 + lan::kTwoIpWindowMs));  // too long ago (DHCP move)
  TEST_ASSERT_FALSE(lan::twoAddresses(a, 0, b, 5000));               // never answered before
  TEST_ASSERT_FALSE(lan::twoAddresses(z, 1000, b, 5000));
}

void test_ssdp_notify_gives_server_string() {
  const char* text = "NOTIFY * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nServer: Linux/4.9 UPnP/1.0 TV/2.0\r\n\r\n";
  Bytes m(text, text + strlen(text));
  const uint8_t sip[4] = {192, 168, 1, 77}, dip[4] = {239, 255, 255, 250};
  const uint8_t dst[6] = {0x01, 0x00, 0x5e, 0x7f, 0xff, 0xfa};
  Bytes f = udp(dst, kRouter, sip, dip, 1900, 1900, m);
  lan::Sighting s;
  TEST_ASSERT_TRUE(lan::parseFrame(f.data(), f.size(), s));
  TEST_ASSERT_EQUAL_UINT8(lan::kSsdp, s.kind);
  TEST_ASSERT_EQUAL_STRING("Linux/4.9 UPnP/1.0 TV/2.0", s.info);
}

void test_netbios_registration_gives_name() {
  Bytes m = {0x12, 0x34, 0x29, 0x10, 0, 1, 0, 0, 0, 0, 0, 1};  // opcode 5 (registration)
  m.push_back(32);
  const char* nm = "DESKTOP-4JK2   ";  // 15 chars + suffix 0x00
  for (int i = 0; i < 16; ++i) {
    const uint8_t c = i < 15 ? uint8_t(nm[i]) : 0;
    m.push_back('A' + (c >> 4));
    m.push_back('A' + (c & 15));
  }
  m.push_back(0);
  const uint8_t sip[4] = {192, 168, 1, 31}, dip[4] = {192, 168, 1, 255};
  Bytes f = udp(kBcast, kPhone, sip, dip, 137, 137, m);
  lan::Sighting s;
  TEST_ASSERT_TRUE(lan::parseFrame(f.data(), f.size(), s));
  TEST_ASSERT_EQUAL_UINT8(lan::kNetbios, s.kind);
  TEST_ASSERT_EQUAL_STRING("DESKTOP-4JK2", s.name);
}

void test_other_traffic_is_not_interesting() {
  const uint8_t sip[4] = {192, 168, 1, 2}, dip[4] = {8, 8, 8, 8};
  Bytes dns = udp(kRouter, kPhone, sip, dip, 40000, 53, Bytes(20, 0));
  TEST_ASSERT_FALSE(lan::interesting(dns.data(), dns.size()));
  lan::Sighting s;
  TEST_ASSERT_FALSE(lan::parseFrame(dns.data(), dns.size(), s));
  Bytes v6 = eth(kRouter, kPhone, 0x86dd);
  v6.resize(80, 0);
  TEST_ASSERT_FALSE(lan::interesting(v6.data(), v6.size()));
}

void test_truncated_and_random_frames_never_crash() {
  // Every prefix of every good frame, then random bytes.
  Bytes opt = {12, 7, 'P', 'i', 'x', 'e', 'l', '-', '7'};
  const uint8_t z[4] = {0, 0, 0, 0}, all[4] = {255, 255, 255, 255};
  Bytes f = udp(kBcast, kPhone, z, all, 68, 67, dhcp(1, kPhone, opt));
  lan::Sighting s;
  for (size_t n = 0; n <= f.size(); ++n) {
    Bytes cut(f.begin(), f.begin() + n);
    lan::interesting(cut.data(), cut.size());
    lan::parseFrame(cut.data(), cut.size(), s);
  }
  srand(7);
  for (int i = 0; i < 2000; ++i) {
    Bytes r(rand() % 600);
    for (auto& x : r) x = rand();
    if (r.size() > 23 && (i & 1)) { r[12] = 0x08; r[13] = 0; r[14] = 0x45; r[23] = 17; }
    lan::parseFrame(r.data(), r.size(), s);
  }
  TEST_PASS();
}

}  // namespace

void setUp() {}
void tearDown() {}

int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_arp_request_gives_sender_mac_and_ip);
  RUN_TEST(test_arp_reply_is_marked_as_an_answer);
  RUN_TEST(test_dhcp_request_gives_name_vendor_class_and_requested_ip);
  RUN_TEST(test_dhcp_offer_marks_the_server_and_router);
  RUN_TEST(test_mdns_answer_gives_host_name_and_service);
  RUN_TEST(test_mdns_pointer_loop_does_not_hang);
  RUN_TEST(test_mdns_services_answer_to_the_board);
  RUN_TEST(test_mdns_instance_name_is_a_fallback_name);
  RUN_TEST(test_gateway_watch_flags_a_second_claimant);
  RUN_TEST(test_two_addresses_needs_both_recent);
  RUN_TEST(test_ssdp_notify_gives_server_string);
  RUN_TEST(test_netbios_registration_gives_name);
  RUN_TEST(test_other_traffic_is_not_interesting);
  RUN_TEST(test_truncated_and_random_frames_never_crash);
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
