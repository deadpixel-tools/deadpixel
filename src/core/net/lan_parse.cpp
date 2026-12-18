// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/net/lan_parse.h"

#include <string.h>

namespace lan {
namespace {

constexpr uint16_t kEthArp = 0x0806;
constexpr uint16_t kEthIpv4 = 0x0800;
constexpr uint8_t kProtoUdp = 17;
constexpr uint16_t kPortDhcpServer = 67, kPortDhcpClient = 68;
constexpr uint16_t kPortMdns = 5353, kPortSsdp = 1900, kPortNbns = 137;
constexpr size_t kEth = 14;

uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }

bool isGroup(const uint8_t* mac) { return mac[0] & 0x01; }
bool isZero(const uint8_t* p, size_t n) {
  for (size_t i = 0; i < n; ++i) if (p[i]) return false;
  return true;
}

// Copies printable ASCII only (names come from strangers' devices; the phone
// shows them, so no control characters), at most outLen-1 bytes.
void copyText(char* out, size_t outLen, const uint8_t* src, size_t n) {
  size_t j = 0;
  for (size_t i = 0; i < n && j + 1 < outLen; ++i) {
    const uint8_t c = src[i];
    if (c == 0) break;
    out[j++] = (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '?';
  }
  out[j] = '\0';
}

// Where the UDP payload starts, and its ports. False if not IPv4/UDP or cut short.
struct Udp {
  const uint8_t* ip;     // IPv4 header
  const uint8_t* data;   // UDP payload
  size_t len;            // payload bytes we actually have
  uint16_t sport, dport;
};

bool udpOf(const uint8_t* f, size_t len, Udp& u) {
  if (len < kEth + 20 || be16(f + 12) != kEthIpv4) return false;
  const uint8_t* ip = f + kEth;
  if ((ip[0] >> 4) != 4) return false;
  const size_t ihl = static_cast<size_t>(ip[0] & 0x0f) * 4;
  if (ihl < 20 || ip[9] != kProtoUdp) return false;
  if (len < kEth + ihl + 8) return false;
  // Only the first fragment carries the UDP header.
  if ((be16(ip + 6) & 0x1fff) != 0) return false;
  const uint8_t* udp = ip + ihl;
  u.ip = ip;
  u.sport = be16(udp);
  u.dport = be16(udp + 2);
  u.data = udp + 8;
  u.len = len - (kEth + ihl + 8);
  return true;
}

bool portIs(const Udp& u, uint16_t p) { return u.sport == p || u.dport == p; }

// --- ARP --------------------------------------------------------------------

bool parseArp(const uint8_t* f, size_t len, Sighting& s) {
  if (len < kEth + 28) return false;
  const uint8_t* a = f + kEth;
  if (be16(a) != 1 || be16(a + 2) != kEthIpv4 || a[4] != 6 || a[5] != 4) return false;
  const uint8_t* sha = a + 8;
  const uint8_t* spa = a + 14;
  if (isGroup(sha) || isZero(sha, 6)) return false;
  s.kind = kArp;
  s.arpReply = be16(a + 6) == 2;
  memcpy(s.mac, sha, 6);
  memcpy(s.ip, spa, 4);  // 0.0.0.0 for an "is this address free?" probe
  return true;
}

// --- DHCP -------------------------------------------------------------------

bool parseDhcp(const Udp& u, const uint8_t* f, Sighting& s) {
  if (u.len < 240) return false;
  const uint8_t* b = u.data;
  if (be16(b + 236) != 0x6382 || be16(b + 238) != 0x5363) return false;  // magic cookie
  const uint8_t op = b[0];
  if (b[1] != 1 || b[2] != 6) return false;  // Ethernet, 6-byte MAC
  s.kind = kDhcp;
  s.isServer = (op == 2);
  if (s.isServer) {
    memcpy(s.mac, f + 6, 6);   // the router that answered
    memcpy(s.ip, u.ip + 12, 4);
  } else {
    memcpy(s.mac, b + 28, 6);  // chaddr: the client's own MAC
    memcpy(s.ip, b + 12, 4);   // ciaddr (0 until it has an address)
  }
  // Options: code, length, value...
  size_t i = 240;
  while (i < u.len) {
    const uint8_t code = b[i];
    if (code == 255) break;
    if (code == 0) { ++i; continue; }
    if (i + 1 >= u.len) break;
    const uint8_t n = b[i + 1];
    const uint8_t* v = b + i + 2;
    if (i + 2 + n > u.len) break;
    if (!s.isServer && code == 12) copyText(s.name, sizeof(s.name), v, n);
    if (!s.isServer && code == 60) copyText(s.info, sizeof(s.info), v, n);
    if (!s.isServer && code == 50 && n == 4 && isZero(s.ip, 4)) memcpy(s.ip, v, 4);
    if (s.isServer && code == 3 && n >= 4) memcpy(s.router, v, 4);
    i += 2 + n;
  }
  if (isGroup(s.mac) || isZero(s.mac, 6)) return false;
  return true;
}

// --- mDNS -------------------------------------------------------------------

// Reads a DNS name at `at` into `out` as dotted text. Follows compression
// pointers (at most 8, so a pointer loop can't hang us). Returns the offset
// just after the name in the record, or 0 if malformed.
size_t dnsName(const uint8_t* m, size_t len, size_t at, char* out, size_t outLen) {
  size_t pos = at, after = 0, j = 0;
  int jumps = 0;
  if (outLen) out[0] = '\0';
  while (pos < len) {
    const uint8_t n = m[pos];
    if (n == 0) {
      if (!after) after = pos + 1;
      if (outLen) out[j < outLen ? j : outLen - 1] = '\0';
      return after;
    }
    if ((n & 0xc0) == 0xc0) {
      if (pos + 1 >= len || ++jumps > 8) return 0;
      if (!after) after = pos + 2;
      pos = static_cast<size_t>((n & 0x3f) << 8 | m[pos + 1]);
      continue;
    }
    if (n & 0xc0) return 0;
    if (pos + 1 + n > len) return 0;
    for (size_t k = 0; k < n; ++k) {
      if (j + 2 < outLen) {
        const uint8_t c = m[pos + 1 + k];
        out[j++] = (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '?';
      }
    }
    if (j + 2 < outLen) out[j++] = '.';
    pos += 1 + n;
  }
  return 0;
}

void stripSuffix(char* s, const char* suffix) {
  const size_t n = strlen(s), k = strlen(suffix);
  if (n >= k && strcmp(s + n - k, suffix) == 0) s[n - k] = '\0';
}

bool parseMdns(const Udp& u, const uint8_t* f, Sighting& s) {
  if (u.len < 12) return false;
  const uint8_t* m = u.data;
  s.kind = kMdns;
  memcpy(s.mac, f + 6, 6);
  memcpy(s.ip, u.ip + 12, 4);
  const bool response = m[2] & 0x80;
  if (!response) return true;  // a question: we still learn it is there
  const uint16_t qd = be16(m + 4);
  const uint16_t rr = be16(m + 6) + be16(m + 8) + be16(m + 10);
  char name[64];
  char inst[sizeof(s.name)] = "";
  size_t pos = 12;
  for (uint16_t q = 0; q < qd && pos; ++q) {
    pos = dnsName(m, u.len, pos, name, sizeof(name));
    if (pos) pos += 4;
  }
  for (uint16_t r = 0; r < rr && r < 24 && pos && pos + 10 <= u.len; ++r) {
    pos = dnsName(m, u.len, pos, name, sizeof(name));
    if (!pos || pos + 10 > u.len) break;
    const uint16_t type = be16(m + pos);
    const uint16_t rdlen = be16(m + pos + 8);
    const size_t rdata = pos + 10;
    if (rdata + rdlen > u.len) break;
    if (type == 1 && rdlen == 4 && !s.name[0]) {        // A: host name -> address
      stripSuffix(name, ".");
      stripSuffix(name, ".local");
      copyText(s.name, sizeof(s.name), reinterpret_cast<const uint8_t*>(name), strlen(name));
    } else if (type == 12 && !s.info[0] && strcmp(name, "_services._dns-sd._udp.local.") == 0) {
      // Answer to "which services are here?" (the check-up's one-shot
      // question): the service type is in the record's data.
      char svc[64];
      if (dnsName(m, u.len, rdata, svc, sizeof(svc)) && svc[0] == '_') {
        stripSuffix(svc, ".");
        stripSuffix(svc, ".local");
        copyText(s.info, sizeof(s.info), reinterpret_cast<const uint8_t*>(svc), strlen(svc));
      }
    } else if (type == 12 && name[0] == '_') {  // PTR: a service type
      // Its data is the device's own instance name ("Lounge TV._googlecast
      // ._tcp.local"): kept as a fallback name, since answers to a direct
      // question often leave out the A / SRV records with the host name.
      if (!inst[0]) {
        char full[64];
        if (dnsName(m, u.len, rdata, full, sizeof(full))) {
          char* dot = strchr(full, '.');
          if (dot && dot != full) *dot = '\0';
          if (full[0] != '_') copyText(inst, sizeof(inst), reinterpret_cast<const uint8_t*>(full), strlen(full));
        }
      }
      if (!s.info[0]) {
        stripSuffix(name, ".");
        stripSuffix(name, ".local");
        copyText(s.info, sizeof(s.info), reinterpret_cast<const uint8_t*>(name), strlen(name));
      }
    } else if (type == 33 && !s.name[0] && rdlen > 6) {  // SRV: target host
      char target[64];
      if (dnsName(m, u.len, rdata + 6, target, sizeof(target))) {
        stripSuffix(target, ".");
        stripSuffix(target, ".local");
        copyText(s.name, sizeof(s.name), reinterpret_cast<const uint8_t*>(target), strlen(target));
      }
    }
    pos = rdata + rdlen;
  }
  if (!s.name[0] && inst[0]) memcpy(s.name, inst, sizeof(s.name));
  return true;
}

// --- SSDP -------------------------------------------------------------------

bool parseSsdp(const Udp& u, const uint8_t* f, Sighting& s) {
  s.kind = kSsdp;
  memcpy(s.mac, f + 6, 6);
  memcpy(s.ip, u.ip + 12, 4);
  // Look for a "SERVER:" header line (case doesn't matter in HTTP headers).
  const uint8_t* p = u.data;
  const size_t n = u.len;
  for (size_t i = 0; i + 7 < n; ++i) {
    if (i != 0 && p[i - 1] != '\n') continue;
    static const char kKey[] = "server:";
    size_t k = 0;
    while (k < 7 && (p[i + k] | 0x20) == kKey[k]) ++k;
    if (k < 7) continue;
    size_t v = i + 7;
    while (v < n && p[v] == ' ') ++v;
    size_t e = v;
    while (e < n && p[e] != '\r' && p[e] != '\n') ++e;
    copyText(s.info, sizeof(s.info), p + v, e - v);
    break;
  }
  return true;
}

// --- NetBIOS name service ---------------------------------------------------

bool parseNbns(const Udp& u, const uint8_t* f, Sighting& s) {
  if (u.len < 12 + 34) return false;
  const uint8_t* m = u.data;
  s.kind = kNetbios;
  memcpy(s.mac, f + 6, 6);
  memcpy(s.ip, u.ip + 12, 4);
  const uint8_t opcode = (m[2] >> 3) & 0x0f;
  // Registration (5) and refresh (8, 9) announce the sender's own name; a
  // query (0) asks about someone else's, so its name isn't the sender's.
  if (opcode != 5 && opcode != 8 && opcode != 9) return true;
  if (m[12] != 32) return true;
  char name[17];
  for (int i = 0; i < 16; ++i) {
    const uint8_t hi = m[13 + 2 * i] - 'A', lo = m[14 + 2 * i] - 'A';
    if (hi > 15 || lo > 15) return true;
    name[i] = static_cast<char>(hi << 4 | lo);
  }
  name[15] = '\0';  // byte 16 is the service suffix
  int e = 14;
  while (e >= 0 && name[e] == ' ') name[e--] = '\0';
  copyText(s.name, sizeof(s.name), reinterpret_cast<const uint8_t*>(name), strlen(name));
  return true;
}

}  // namespace

bool interesting(const uint8_t* f, size_t len) {
  if (len < kEth) return false;
  const uint16_t type = be16(f + 12);
  if (type == kEthArp) return true;
  Udp u;
  if (!udpOf(f, len, u)) return false;
  return portIs(u, kPortDhcpServer) || portIs(u, kPortDhcpClient) || portIs(u, kPortMdns) ||
         portIs(u, kPortSsdp) || portIs(u, kPortNbns);
}

bool parseFrame(const uint8_t* f, size_t len, Sighting& out) {
  out = Sighting();
  if (!f || len < kEth) return false;
  if (be16(f + 12) == kEthArp) return parseArp(f, len, out);
  Udp u;
  if (!udpOf(f, len, u)) return false;
  bool ok = false;
  if (u.dport == kPortDhcpServer || u.dport == kPortDhcpClient) ok = parseDhcp(u, f, out);
  else if (portIs(u, kPortMdns)) ok = parseMdns(u, f, out);
  else if (portIs(u, kPortSsdp)) ok = parseSsdp(u, f, out);
  else if (portIs(u, kPortNbns)) ok = parseNbns(u, f, out);
  if (ok && (isGroup(out.mac) || isZero(out.mac, 6))) return false;
  return ok;
}

void GatewayWatch::reset(const uint8_t gwIp[4]) {
  *this = GatewayWatch();
  if (gwIp) memcpy(gw_, gwIp, 4);
}

bool GatewayWatch::see(const uint8_t mac[6], const uint8_t ip[4]) {
  if (!mac || !ip || isZero(gw_, 4) || memcmp(ip, gw_, 4) != 0 || isZero(mac, 6) || isGroup(mac)) return false;
  if (!haveFirst_) {
    memcpy(first_, mac, 6);
    haveFirst_ = true;
    return false;
  }
  if (memcmp(mac, first_, 6) == 0) return false;
  memcpy(other_, mac, 6);
  changed_ = true;
  if (claims_ < 0xFFFF) ++claims_;
  return true;
}

bool twoAddresses(const uint8_t prevIp[4], uint32_t prevMs, const uint8_t newIp[4], uint32_t nowMs) {
  if (!prevIp || !newIp || isZero(prevIp, 4) || isZero(newIp, 4) || memcmp(prevIp, newIp, 4) == 0) return false;
  return prevMs != 0 && nowMs - prevMs < kTwoIpWindowMs;
}

}  // namespace lan
