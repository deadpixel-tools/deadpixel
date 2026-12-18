// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// checkup_rules.h: the Network Check-up's "over the air" report card
// (docs/network-checkup.md, Part A), as pure logic with no Arduino or WiFi
// calls, so it is unit-tested on the PC (test/common/test_checkup_rules).
//
// checkup.cpp gathers the facts about the joined network (its encryption,
// WPS, signal, how many neighbours share its channel, DeadPixel alerts that
// name it) into an AirInput. airCheck() turns them into one Row per check:
// a severity and the learn.json key of the card that explains it. Passed
// checks are rows too (severity Ok), so the report also teaches what "good"
// looks like.
//
// Nothing here sends anything: Part A only uses what the router already
// broadcasts and what DeadPixel already knows.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace chk {

// Ordered: a bigger number is worse.
enum Sev : uint8_t { kOk = 0, kInfo = 1, kLow = 2, kMedium = 3, kHigh = 4 };

// Encryption, simplified from ESP-IDF's wifi_auth_mode_t (checkup.cpp maps
// it), so these rules don't depend on the WiFi headers.
enum class Sec : uint8_t {
  Unknown,
  Open,
  Wep,
  Wpa,         // the original WPA (2003): TKIP
  WpaWpa2,     // mixed mode: old WPA devices still allowed
  Wpa2,
  Wpa2Wpa3,    // transition mode
  Wpa3,
  Enterprise,  // a login per person (offices, schools)
  Owe,         // "Enhanced Open": open, but encrypted
};

struct AirInput {
  Sec sec = Sec::Unknown;
  bool tkip = false;         // the network still uses the TKIP cipher
  bool wps = false;          // WPS switched on
  int8_t rssi = 0;           // signal where the board sits, dBm
  int16_t neighbours = -1;   // other networks on or overlapping its channel
                             // in the last scan; -1 = no recent scan
  uint8_t lookalikes = 0;    // DeadPixel alerts naming this network
};

// Which check a row belongs to (the phone groups and orders by it).
enum class Check : uint8_t { Encryption, Wps, Signal, Channel, Lookalike };

struct Row {
  Check check;
  Sev sev;
  const char* key;  // learn.json entry that explains this result
};

constexpr size_t kMaxRows = 5;  // one per Check
// Below this the board (and so probably devices in the same spot) gets a
// weak, slow link.
constexpr int8_t kWeakRssi = -75;
// This many other networks on or overlapping the channel = crowded.
constexpr int16_t kCrowded = 8;

// Fills `out` (room for kMaxRows) and returns how many rows were written.
size_t airCheck(const AirInput& in, Row* out, size_t max);

// Report card grade: 'A' (nothing to fix) to 'D' (fix this), and 'F' when
// the network has no real protection at all (open or WEP).
char grade(const Row* rows, size_t n);

Sev worst(const Row* rows, size_t n);
// The same letters for one severity: A (ok/info), B (low), C (medium),
// D (high). Used for each device in the port check and its overall result.
char gradeOf(Sev worstSev);

// A port forward the router lists over UPnP (read-only, upnp_parse.h):
// a hole from the internet to a device at home. High if it reaches a
// service from kPorts that is risky (Medium or worse there, or file
// sharing), Medium for any other service on the list, Low for a port we
// don't know (often a game console or an app that asked for it). A forward
// that is switched off is Info.
Sev forwardSev(uint16_t intPort, bool enabled);

const char* sevName(Sev s);      // "ok" "info" "low" "medium" "high"
const char* checkName(Check c);  // "encryption" "wps" "signal" ...
const char* title(const char* key);  // short title for a row's key
const char* secName(Sec s);      // "WPA2", "Open", ...

// --- Part B: the device sweep ------------------------------------------------
// Which addresses the sweep may ask "who has this address?" (ARP). Only the
// board's own subnet, and never more than the /24 around its own address
// (254 addresses), whatever the network's mask says. Addresses are IPv4 in
// host order (192.168.1.40 = 0xC0A80128).
struct SweepRange {
  uint32_t first = 0;  // first address to ask (network + 1)
  uint32_t last = 0;   // last address to ask (broadcast - 1)
  bool capped = false; // the network is bigger than a /24: only part is checked
};
// False when there is nothing sensible to sweep (no address, a /31 or /32).
bool sweepRange(uint32_t ownIp, uint32_t mask, SweepRange& out);

// The pace the spec sets: one ARP question at a time, at least this far
// apart, and a second pass for addresses that stayed quiet.
constexpr uint32_t kSweepGapMs = 25;
constexpr uint32_t kSweepSettleMs = 1500;  // wait for late answers after a pass

// --- Part B: the port check ---------------------------------------------------
// A short, fixed list of TCP ports ("doors") that are worth knowing about on
// a home network. Each one is checked with a plain connect that is closed
// again straight away: nothing is sent over the connection, no logins, no
// banners yet. The list and the base severities follow
// docs/network-checkup.md; port 1900 (UPnP) is UDP and is left for later.
struct Port {
  uint16_t port;
  const char* service;  // short name for the phone ("Telnet")
  const char* key;      // learn.json card: what it is, why, how to fix
  Sev sev;              // starting point; portSev() adjusts it
};
constexpr size_t kPortCount = 17;
extern const Port kPorts[kPortCount];

const Port* portInfo(uint16_t port);  // nullptr if not on the list
// Severity of an open port on one device. The router itself is allowed
// a DNS server; everything else uses the table.
Sev portSev(uint16_t port, bool isGateway);

// Pacing for the port check (spec "Rate limits").
constexpr uint8_t kMaxInFlight = 4;         // connections open at once
constexpr uint32_t kConnectTimeoutMs = 800;  // no answer by then = closed

// Two 2.4 GHz channels overlap when they are less than 5 apart (1, 6 and 11
// don't overlap each other).
bool overlaps(uint8_t a, uint8_t b);

}  // namespace chk
