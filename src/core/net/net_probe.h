// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// net_probe.h: the ONLY place in DeadPixel that sends packets to devices on
// a joined network. Used by the opt-in Network Check-up (checkup.cpp), which
// checks the Settings switch and the per-network permission
// (checkup::allowedHere()) before every single call.
//
// What it sends:
//   - an ordinary ARP request, "who has 192.168.1.23?",
// with the board's own, real address as the sender. It is the same question
// every phone and laptop asks before talking to another device on the
// network. No spoofing: never a fake sender, never an unasked-for ARP reply
// (that would be ARP spoofing / man-in-the-middle, which DeadPixel never
// does; see docs/network-checkup.md "Hard rules" and the guardrail check).
//
//   - a TCP "connect check" to one port of one device (the port check):
//     the board opens a connection and, whatever the answer, closes it
//     again at once (with a reset, so no half-closed connections pile up).
//     Not one byte is sent over the connection: no logins, no passwords,
//     no requests. At most chk::kMaxInFlight are open at a time.
//
//   - UPnP, READ-ONLY, to the router only: one "is there an Internet
//     Gateway Device?" question (SSDP M-SEARCH, first straight to the
//     router, then to the usual SSDP group if it stays quiet), one GET of
//     the description it points to, and one GetGenericPortMappingEntry
//     question per port forward. Never an action that changes the router
//     (no Add/Delete port mapping: guardrail check).
//
//   - one-shot name questions, right after the device sweep: ONE mDNS
//     question ("which services are here?" plus a fixed list of the
//     usual home service types) to 224.0.0.251 and ONE SSDP "who is
//     here?" (upnp:rootdevice) to 239.255.255.250, both with TTL 1 so
//     they never leave the network. Answers arrive through lan_watch.
//
//   - on an open door, a read-only look (the port check): FTP, SSH and
//     Telnet say a first line by themselves (we only listen); a web page
//     on port 80 / 8080 gets ONE fixed "GET /" for its start page. No
//     logins, no forms, no other paths (probe_parse.h reads the answers).
//
// ARP answers come back through the passive LAN watcher (lan_watch.h),
// which already copies ARP frames off the joined network.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace net_probe {

// Find the joined network's interface. False if the board isn't on one.
bool ready();

// Ask "who has `ip`?" (IPv4, host order) on the joined network. Hands the
// request to the network stack's own task and returns straight away;
// false if the stack's queue was full (try again on the next step).
bool arpWhoHas(uint32_t ip);

// Port check. tcpOpen starts a non-blocking connect to ip:port (host
// order) and returns a handle, or -1 (not on our subnet, or no free
// socket: try again later). tcpPoll: 0 still waiting, 1 open (it
// answered), 2 closed (refused or failed). tcpClose ends it either way;
// call it exactly once per handle.
int tcpOpen(uint32_t ip, uint16_t port);
// ip (host order) is on the joined network's subnet and isn't the board.
bool onOwnSubnet(uint32_t ip);
int tcpPoll(int handle);
void tcpClose(int handle);

// UPnP (read-only, router only: anything else is refused). ssdpAsk sends
// the M-SEARCH (group = to 239.255.255.250 instead of the router) and
// returns a UDP handle, or -1. ssdpRead: bytes read (buf NUL-terminated),
// 0 nothing yet, -1 error; `from` = sender, host order. udpClose ends it.
int ssdpAsk(uint32_t routerIp, bool group);
int ssdpRead(int handle, char* buf, size_t len, uint32_t& from);
void udpClose(int handle);
// On a connected tcpOpen handle to the router: send a GET of `path`
// (serviceType == nullptr) or a GetGenericPortMappingEntry(index) for
// that service. tcpRead: bytes, 0 nothing yet, -2 closed by the router
// (answer complete), -1 error.
bool httpAsk(int handle, uint32_t routerIp, uint16_t port, const char* path, const char* serviceType, int index);
int tcpRead(int handle, char* buf, size_t len);
// The joined network's router (host order), 0 if unknown.
uint32_t router();

// One-shot name question: mdns = the mDNS service question, else the SSDP
// one. Returns a UDP handle (drain with ssdpRead, end with udpClose) or -1.
int namesAsk(bool mdns);
// On a connected tcpOpen handle to ip:port (80 or 8080, own subnet only):
// send the one fixed "GET /" for the start page. Read with tcpRead.
bool pageAsk(int handle, uint32_t ip, uint16_t port);

}  // namespace net_probe
