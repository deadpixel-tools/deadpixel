// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// lan_parse.h: reads the "chatter" devices on a home network broadcast to
// everyone, and pulls out who said it. Pure code: no radio, no Arduino, so
// the host unit tests can feed it hand-made frames.
//
// Once DeadPixel has joined a network (Stage 7), every device on it keeps
// announcing itself to the whole network without being asked:
//
//   ARP       "who has 192.168.1.20? tell 192.168.1.7" - every device does
//             this before it talks to another one. Gives a MAC + IP pair.
//   DHCP      a device asking the router for an address. The request often
//             carries the device's own name ("Pixel-7", "LivingRoomTV") and
//             a "vendor class" ("android-dhcp-14", "MSFT 5.0").
//   mDNS      Apple Bonjour / Google Cast / printers saying "I am
//             office-printer.local, I offer _ipp._tcp".
//   SSDP      UPnP devices (TVs, routers, speakers) saying "NOTIFY: I'm a
//             Linux/3.14 UPnP/1.0 MediaRenderer".
//   NetBIOS   older Windows-style name announcements ("DESKTOP-4JK2").
//
// DeadPixel only READS these as they go past. It never asks a device
// anything, never scans ports and never sends ARP or other probes: that is
// the opt-in Network Check-up (docs/network-checkup.md), not this.
//
// Input is one Ethernet II frame (what the WiFi driver hands the network
// stack: 6-byte destination, 6-byte source, 2-byte type, payload). Frames
// may be cut short (we copy at most kMaxCopy bytes); every read is bounds-
// checked, so a short or malformed frame just yields less.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace lan {

// Most we copy out of one frame: DHCP's fixed part is 240 bytes and the
// options with the name follow; mDNS names sit near the start.
constexpr size_t kMaxCopy = 576;

enum Kind : uint8_t {
  kArp = 1,
  kDhcp = 2,
  kMdns = 4,
  kSsdp = 8,
  kNetbios = 16,
  // An ARP *reply* reached the board. On a switched home network that
  // almost always answers the board's own "who has?", i.e. the Network
  // Check-up's device sweep (or the board looking up its router).
  kAnswered = 32,
};

// One thing heard about one device.
struct Sighting {
  uint8_t kind = 0;       // one Kind bit
  uint8_t mac[6] = {0};   // the device's MAC (ARP sender, DHCP client, frame source)
  uint8_t ip[4] = {0};    // its IPv4 address, 0.0.0.0 if not known from this frame
  char name[33] = "";     // host name it gave, if any
  char info[33] = "";     // DHCP vendor class, mDNS service type or SSDP server
  bool arpReply = false;  // ARP: opcode 2 (an answer, not a question)
  bool isServer = false;  // DHCP: sent by the router (offer/ack) rather than a client
  uint8_t router[4] = {0};  // DHCP offer/ack: the router (gateway) option
};

// Reads one frame. Returns true if it was one of the kinds above and `out`
// says something about a device.
bool parseFrame(const uint8_t* frame, size_t len, Sighting& out);

// Should the receive hook copy this frame at all? A cheap look at the first
// 42 bytes only (Ethernet + IPv4 + UDP headers), for use inside the WiFi
// driver's task where time matters.
bool interesting(const uint8_t* frame, size_t len);

// --- Spoof hints (Network Check-up, "look-alike / spoof hint") -------------------
// ARP spoofing (a man-in-the-middle trick DeadPixel never does) works by a
// second device claiming the router's address. These rules only WATCH the
// ARP sender fields the LAN watcher already copies; nothing is sent.

// Who claims the router's address. reset() on joining (or when the router's
// address changes); see() for every ARP sighting. The first MAC that
// claims the address is taken as the router; any other MAC claiming it
// afterwards is a "changed" hint.
class GatewayWatch {
 public:
  void reset(const uint8_t gwIp[4]);
  // True when this sighting is a claim from a MAC other than the first one
  // (the first time each different MAC shows up, and every time after).
  bool see(const uint8_t mac[6], const uint8_t ip[4]);
  bool changed() const { return changed_; }
  const uint8_t* firstMac() const { return first_; }
  const uint8_t* otherMac() const { return other_; }  // the latest other claimant
  uint16_t otherClaims() const { return claims_; }

 private:
  uint8_t gw_[4] = {0};
  uint8_t first_[6] = {0};
  uint8_t other_[6] = {0};
  bool haveFirst_ = false;
  bool changed_ = false;
  uint16_t claims_ = 0;
};

// One MAC answering ARP for two addresses within kTwoIpWindowMs: either a
// WiFi extender / mesh node answering for the devices behind it, or one
// device pretending to be another. `prevIp` answered at `prevMs`.
constexpr uint32_t kTwoIpWindowMs = 120000;
bool twoAddresses(const uint8_t prevIp[4], uint32_t prevMs, const uint8_t newIp[4], uint32_t nowMs);

}  // namespace lan
