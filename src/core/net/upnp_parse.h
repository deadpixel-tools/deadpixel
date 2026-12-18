// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// upnp_parse.h: the reading half of the Network Check-up's UPnP step
// (docs/network-checkup.md, "UPnP is on"). Pure code: no sockets, no
// Arduino, so the host unit tests feed it hand-made router answers.
//
// UPnP lets apps and games ask the router to open a "port forward": a hole
// from the internet to one device at home. Most routers will also tell any
// device on the network which forwards are open right now. DeadPixel asks
// only that (read-only), never to add, change or remove one.
//
// The three answers read here, all from the router itself:
//   1. its SSDP answer: "LOCATION: http://192.168.1.1:5000/rootDesc.xml",
//      where its description lives;
//   2. that description (XML, a few KB, read in small pieces): which
//      service holds the port forwards (WANIPConnection or
//      WANPPPConnection) and its "controlURL";
//   3. one SOAP answer per forward (GetGenericPortMappingEntry, index 0,
//      1, 2...): external port, protocol, inside device and port, enabled,
//      description. A SOAP "fault" means there are no more.
// Everything here is bounds-checked: a cut-off or odd answer gives less,
// never a read past the buffer.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace upnp {

// --- 1. SSDP answer -----------------------------------------------------------

// A URL on the router: http://a.b.c.d[:port]/path. Host names are refused
// (we only ever talk to the router's own address).
struct Url {
  uint32_t ip = 0;  // host order
  uint16_t port = 80;
  char path[96] = "/";
};
bool parseUrl(const char* s, size_t len, Url& out);

// Finds the LOCATION header in an SSDP answer and parses it.
bool ssdpLocation(const char* msg, size_t len, Url& out);

// --- 2. The description XML, read in pieces -----------------------------------

// Feed the XML as it arrives. Watches each <service> for a serviceType
// containing WANIPConnection or WANPPPConnection and keeps its controlURL
// and full serviceType. Tags may be split across pieces.
class DescScanner {
 public:
  void feed(const char* data, size_t len);
  bool found() const { return found_; }
  const char* controlUrl() const { return control_; }
  const char* serviceType() const { return type_; }

 private:
  void element(const char* name, const char* text);
  // Holds the unfinished tail of the last piece (a tag or a value cut in two).
  char carry_[160] = "";
  size_t carryLen_ = 0;
  char curType_[80] = "";
  char curControl_[96] = "";
  char type_[80] = "";
  char control_[96] = "";
  bool found_ = false;
};

// Turns a controlURL (absolute "http://..." or a path) into a Url, using
// the description's own address for a relative one.
bool controlUrl(const char* control, const Url& base, Url& out);

// --- 3. One port forward --------------------------------------------------------

struct Mapping {
  uint16_t extPort = 0;
  bool tcp = true;
  uint32_t client = 0;     // inside device, host order (0 = not an address)
  uint16_t intPort = 0;
  bool enabled = true;
  bool anyRemote = true;   // NewRemoteHost empty: open to the whole internet
  char desc[33] = "";      // the app's own label ("Plex", "Xbox 3074 UDP")
};

enum class Answer : uint8_t {
  Entry,    // a forward, in `out`
  End,      // a SOAP fault: no forward at this index (the list ended)
  Refused,  // HTTP 401/403/500 without a fault code we know: router says no
  Garbled,  // not a SOAP answer we can read
};
// `body` is the whole HTTP answer (status line, headers, XML).
Answer parseEntry(const char* body, size_t len, Mapping& out);

// The value between <tag> and </tag> (namespace prefixes ignored), copied
// into out (cut to fit, NUL-terminated). False if the tag isn't there.
bool tagValue(const char* xml, size_t len, const char* tag, char* out, size_t outLen);

}  // namespace upnp
