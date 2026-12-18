// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/devices.h"

#include "core/bus.h"
#include "core/log.h"
#include "core/safe_text.h"
#include "core/trusted.h"
#include "core/recon/demo.h"
#include "core/recon/fingerprint.h"
#include "core/recon/oui.h"
#include "core/recon/sniffer.h"

namespace devices {
namespace {

Ap aps[kMaxAps];
Client clients[kMaxClients];
uint32_t evicted = 0;  // bumps whenever an entry is replaced or cleared

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
bool isZero(const uint8_t* m) {
  for (int i = 0; i < 6; ++i) if (m[i]) return false;
  return true;
}
// Group (multicast/broadcast) addresses have the lowest bit of byte 0 set.
bool isGroup(const uint8_t* m) { return m[0] & 0x01; }

void macStr(const uint8_t* m, char out[18]) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

bool parseMac(const char* s, uint8_t out[6]) {
  if (!s) return false;
  unsigned v[6];
  if (sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
    return false;
  }
  for (int i = 0; i < 6; ++i) out[i] = static_cast<uint8_t>(v[i]);
  return true;
}

// find*() look an address up; add*() also claim a free entry, or replace the
// one heard least recently when the table is full.
Ap* findAp(const uint8_t* bssid) {
  for (Ap& a : aps) if (a.used && memcmp(a.bssid, bssid, 6) == 0) return &a;
  return nullptr;
}

Ap* addAp(const uint8_t* bssid, uint32_t now) {
  if (Ap* a = findAp(bssid)) return a;
  Ap* slot = nullptr;
  for (Ap& a : aps) {
    if (!a.used) { slot = &a; break; }
    if (!slot || a.lastMs < slot->lastMs) slot = &a;
  }
  if (slot->used) evicted++;
  memset(slot, 0, sizeof(*slot));
  slot->used = true;
  memcpy(slot->bssid, bssid, 6);
  slot->firstMs = slot->lastMs = now;
  slot->rssiBest = -127;
  if (!demo::vendorOf(bssid, slot->vendor, sizeof(slot->vendor)) && !oui::isLocallyAdministered(bssid)) {
    oui::lookup(bssid, slot->vendor, sizeof(slot->vendor));
  }
  return slot;
}

Client* findClient(const uint8_t* mac) {
  for (Client& c : clients) if (c.used && memcmp(c.mac, mac, 6) == 0) return &c;
  return nullptr;
}

Client* addClient(const uint8_t* mac, uint32_t now) {
  if (Client* c = findClient(mac)) return c;
  Client* slot = nullptr;
  for (Client& c : clients) {
    if (!c.used) { slot = &c; break; }
    if (!slot || c.lastMs < slot->lastMs) slot = &c;
  }
  if (slot->used) evicted++;
  memset(slot, 0, sizeof(*slot));
  slot->used = true;
  memcpy(slot->mac, mac, 6);
  slot->firstMs = slot->lastMs = now;
  slot->rssi = -127;  // unknown until it transmits something we hear
  if (!demo::vendorOf(mac, slot->vendor, sizeof(slot->vendor)) && !oui::isLocallyAdministered(mac)) {
    oui::lookup(mac, slot->vendor, sizeof(slot->vendor));
  }
  return slot;
}

// Copies an SSID element's bytes into a C string the phone can show (see
// core/safe_text.h: odd bytes become '?'). Returns false for an empty or
// all-zero name (that is how hidden networks advertise).
bool readSsid(const uint8_t* p, uint8_t len, char out[33]) {
  if (len > 32) len = 32;
  bool blank = true;
  for (uint8_t i = 0; i < len; ++i) if (p[i]) blank = false;
  if (blank) { out[0] = '\0'; return false; }
  safe_text::copy(out, 33, p, len);
  return true;
}

// Walks information elements (type, length, value...) in [p, end), calling
// fn(id, data, len). Stops cleanly at a truncated element.
template <typename F>
void forEachIe(const uint8_t* p, const uint8_t* end, F fn) {
  while (p + 2 <= end) {
    const uint8_t id = p[0], len = p[1];
    if (p + 2 + len > end) break;  // cut off by our capture limit
    fn(id, p + 2, len);
    p += 2 + len;
  }
}

// RSN element: version, group cipher, pairwise ciphers, key management
// (AKM) suites, capabilities. AKM type 1 = 802.1X (Enterprise), 2/6 = PSK,
// 8 = SAE (WPA3), 18 = OWE (Enhanced Open). Capability bits 6/7 = PMF.
// WPA2 is only claimed for a WPA2-era AKM (1-6), so a WPA3-only or OWE-only
// network is not labelled WPA2. An element too short to list its AKMs uses
// the standard's default (802.1X), which is WPA2.
void parseRsn(Ap& a, const uint8_t* d, uint8_t len) {
  size_t off = 2 + 4;  // version + group cipher
  if (len < 8 || off + 2 > len) {
    a.sec |= kSecWpa2;
    return;
  }
  const uint16_t pairwise = d[off] | (d[off + 1] << 8);
  off += 2 + 4u * pairwise;
  if (off + 2 > len) {
    a.sec |= kSecWpa2;
    return;
  }
  const uint16_t akms = d[off] | (d[off + 1] << 8);
  off += 2;
  bool any = false;
  for (uint16_t i = 0; i < akms && off + 4 <= len; ++i, off += 4) {
    const uint8_t type = d[off + 3];
    any = true;
    if (type >= 1 && type <= 6) a.sec |= kSecWpa2;
    if (type == 1 || type == 3 || type == 5) a.sec |= kSecEnterprise;
    if (type == 8 || type == 9 || type == 24 || type == 25) a.sec |= kSecWpa3;
    if (type == 11 || type == 12 || type == 13) a.sec |= kSecWpa3 | kSecEnterprise;
    if (type == 18) a.sec |= kSecOwe;
  }
  // No AKM we recognise: still a protected RSN network, so don't call it open.
  if (!any || !(a.sec & (kSecWpa2 | kSecWpa3 | kSecOwe))) a.sec |= kSecWpa2;
  if (off + 2 <= len) {
    const uint16_t caps = d[off] | (d[off + 1] << 8);
    a.pmfRequired = caps & 0x0040;
    a.pmfCapable = caps & 0x0080;
  }
}

// Beacon or probe response body: timestamp(8) interval(2) capability(2) IEs.
// Returns true if THIS frame advertised WPS (a.wps stays on once seen).
bool parseApBody(Ap& a, const uint8_t* body, const uint8_t* end, bool isBeacon,
                 const sniffer::Frame& f) {
  if (body + 12 > end) return false;
  bool wpsHere = false;
  a.intervalTu = body[8] | (body[9] << 8);
  const uint16_t cap = body[10] | (body[11] << 8);
  const bool privacy = cap & 0x0010;
  a.sec = 0;  // recomputed from this frame's elements
  forEachIe(body + 12, end, [&](uint8_t id, const uint8_t* d, uint8_t len) {
    switch (id) {
      case 0: {  // SSID
        char name[33];
        const bool named = readSsid(d, len, name);
        if (isBeacon) {
          a.ssidLen = len;
          if (named) {
            if (!a.hidden || a.revealed == Reveal::None) memcpy(a.ssid, name, 33);
          } else {
            a.hidden = true;
          }
        } else if (named) {  // probe response: the AP says its real name
          if (a.hidden && a.revealed == Reveal::None) {
            a.revealed = Reveal::ProbeResponse;
            memcpy(a.ssid, name, 33);
            char b[18];
            macStr(a.bssid, b);
            LOGI("devices", "hidden network %s is \"%s\" (probe response)", b, name);
            bus::emit("devices.reveal", [&](JsonObject o) {
              o["bssid"] = b; o["ssid"] = name; o["how"] = "probe response";
            });
          } else if (!a.hidden) {
            memcpy(a.ssid, name, 33);
          }
        }
        break;
      }
      case 1: case 50:  // supported / extended rates
        for (uint8_t i = 0; i < len; ++i) {
          const uint8_t r = d[i] & 0x7F;
          if (r > a.maxRate && r != 127) a.maxRate = r;  // 127 = HT/VHT marker
        }
        break;
      case 3:  // DS parameter set: the AP's real channel
        if (len >= 1) a.channel = d[0];
        break;
      case 7:  // country
        if (len >= 2) { a.country[0] = d[0]; a.country[1] = d[1]; a.country[2] = '\0'; }
        break;
      case 45: a.ht = true; break;  // HT capabilities (802.11n)
      case 48: parseRsn(a, d, len); break;
      case 221:  // vendor specific: Microsoft OUI 00:50:f2 type 1 = WPA, 4 = WPS
        if (len >= 4 && d[0] == 0x00 && d[1] == 0x50 && d[2] == 0xF2) {
          if (d[3] == 1) a.sec |= kSecWpa;
          if (d[3] == 4) a.wps = wpsHere = true;
        }
        break;
      case 255:  // extension: id 35 = HE capabilities (802.11ax)
        if (len >= 1 && d[0] == 35) a.he = true;
        break;
    }
  });
  if (privacy && !(a.sec & (kSecWpa | kSecWpa2 | kSecWpa3 | kSecEnterprise | kSecOwe))) a.sec |= kSecWep;
  if (!a.channel) a.channel = f.channel;
  return wpsHere;
}

void addProbed(Client& c, const char* name) {
  for (uint8_t i = 0; i < c.probedCount; ++i) {
    if (strcmp(c.probed[i], name) == 0) return;
  }
  uint8_t slot;
  if (c.probedCount < kProbeSlots) {
    slot = c.probedCount++;
  } else {
    slot = c.probedNext;
    c.probedNext = (c.probedNext + 1) % kProbeSlots;
  }
  strlcpy(c.probed[slot], name, 33);
}

void link(Client& c, const uint8_t* bssid) {
  c.linked = true;
  memcpy(c.bssid, bssid, 6);
}

// ---------------------------------------------------------------------------
// The sniffer consumer: runs in loop() for every queued frame.
// ---------------------------------------------------------------------------
void onFrame(const sniffer::Frame& f) {
  if (f.own || f.captured < 24) return;
  const uint8_t* p = f.data;
  const uint8_t* end = p + f.captured;
  const uint8_t* a1 = p + 4;   // receiver
  const uint8_t* a2 = p + 10;  // transmitter
  const uint8_t* a3 = p + 16;  // BSSID for most management frames
  const uint32_t now = f.ms;

  if (f.kind == sniffer::Kind::Mgmt) {
    switch (f.subtype) {
      case sniffer::kBeacon:
      case sniffer::kProbeResp: {
        if (isGroup(a3) || isZero(a3)) return;
        const bool beacon = f.subtype == sniffer::kBeacon;
        Ap* a = addAp(a3, now);  // APs that only answer probes count too
        a->lastMs = now;
        a->rssi = f.rssi;
        if (f.rssi > a->rssiBest) a->rssiBest = f.rssi;
        if (beacon) a->beacons++;
        const bool wpsHere = parseApBody(*a, p + 24, end, beacon, f);
        if (beacon) {
          // What changed: how this beacon looks, for trusted radios. A beacon
          // cut short by our capture limit may have lost its WPS element, so
          // then fall back to what earlier frames said.
          const bool cut = f.captured < f.length;
          trusted::onBeacon(a->bssid,
                            fp::make(a->sec, a->pmfRequired, a->pmfCapable, wpsHere || (cut && a->wps),
                                     a->channel, a->country),
                            now);
        }
        // A probe response is addressed to the client that asked.
        if (!beacon && !isGroup(a1)) {
          if (Client* c = findClient(a1)) c->lastMs = now;
        }
        return;
      }
      case sniffer::kProbeReq: {
        if (isGroup(a2)) return;
        Client* c = addClient(a2, now);
        c->lastMs = now;
        c->rssi = f.rssi;
        c->channel = f.channel;
        c->frames++;
        c->probes++;
        bool named = false;
        forEachIe(p + 24, end, [&](uint8_t id, const uint8_t* d, uint8_t len) {
          if (id != 0 || named) return;
          char name[33];
          if (readSsid(d, len, name)) { addProbed(*c, name); named = true; }
        });
        if (!named) c->wildcard++;
        return;
      }
      case sniffer::kAssocReq:
      case sniffer::kReassocReq: {
        if (isGroup(a2)) return;
        Client* c = addClient(a2, now);
        c->lastMs = now;
        c->rssi = f.rssi;
        c->channel = f.channel;
        c->frames++;
        link(*c, a1);
        // Body: capability(2) listen interval(2) [reassoc: current AP(6)] IEs.
        const uint8_t* ies = p + 24 + (f.subtype == sniffer::kReassocReq ? 10 : 4);
        forEachIe(ies, end, [&](uint8_t id, const uint8_t* d, uint8_t len) {
          if (id != 0) return;
          char name[33];
          if (!readSsid(d, len, name)) return;
          Ap* a = findAp(a1);
          if (a && a->hidden && a->revealed == Reveal::None) {
            a->revealed = Reveal::Association;
            memcpy(a->ssid, name, 33);
            char b[18];
            macStr(a->bssid, b);
            LOGI("devices", "hidden network %s is \"%s\" (association)", b, name);
            bus::emit("devices.reveal", [&](JsonObject o) {
              o["bssid"] = b; o["ssid"] = name; o["how"] = "association";
            });
          }
        });
        return;
      }
      default:
        return;
    }
  }

  if (f.kind == sniffer::Kind::Data) {
    // Frame control byte 1: bit 0 = to the AP (ToDS), bit 1 = from the AP.
    const bool toDs = p[1] & 0x01, fromDs = p[1] & 0x02;
    const uint8_t* bssid;
    const uint8_t* station;
    if (toDs && !fromDs) { bssid = a1; station = a2; }        // client -> AP
    else if (fromDs && !toDs) { bssid = a2; station = a1; }   // AP -> client
    else return;  // ad-hoc or mesh relay: no single AP/client pair
    if (isGroup(station) || isGroup(bssid)) return;
    Client* c = addClient(station, now);
    c->lastMs = now;
    if (toDs) {  // only frames it sent tell us its signal
      c->rssi = f.rssi;
      c->channel = f.channel;
    }
    c->frames++;
    link(*c, bssid);
    if (Ap* a = findAp(bssid)) a->lastMs = now;
  }
}

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------
const char* revealName(Reveal r) {
  switch (r) {
    case Reveal::ProbeResponse: return "probe response";
    case Reveal::Association: return "association";
    default: return nullptr;
  }
}

void fillSec(const Ap& a, JsonArray out) {
  if (!a.sec) { out.add("open"); return; }
  if (a.sec & kSecWep) out.add("WEP");
  if (a.sec & kSecWpa) out.add("WPA");
  if (a.sec & kSecWpa2) out.add(a.sec & kSecWpa3 ? "WPA2/3" : "WPA2");
  if ((a.sec & kSecWpa3) && !(a.sec & kSecWpa2)) out.add("WPA3");
  if (a.sec & kSecEnterprise) out.add("Enterprise");
  if (a.sec & kSecOwe) out.add("OWE");
}

uint16_t clientCount(const Ap& a) {
  uint16_t n = 0;
  for (const Client& c : clients) {
    if (c.used && c.linked && memcmp(c.bssid, a.bssid, 6) == 0) n++;
  }
  return n;
}

void fillApSummary(const Ap& a, JsonObject o) {
  char b[18];
  macStr(a.bssid, b);
  o["bssid"] = b;
  o["ssid"] = a.ssid;
  if (a.hidden) o["hidden"] = true;
  if (const char* r = revealName(a.revealed)) o["revealed"] = r;
  if (a.vendor[0]) o["vendor"] = a.vendor;
  o["ch"] = a.channel;
  o["rssi"] = a.rssi;
  o["first"] = a.firstMs;
  o["last"] = a.lastMs;
  fillSec(a, o["sec"].to<JsonArray>());
  o["clients"] = clientCount(a);
}

void fillClient(const Client& c, JsonObject o) {
  char m[18];
  macStr(c.mac, m);
  o["mac"] = m;
  if (oui::isLocallyAdministered(c.mac) && !c.vendor[0]) o["rand"] = true;
  if (c.vendor[0]) o["vendor"] = c.vendor;
  if (c.linked) {
    macStr(c.bssid, m);
    o["bssid"] = m;
    if (const Ap* a = findAp(c.bssid)) {
      if (a->ssid[0]) o["ssid"] = a->ssid;
    }
  }
  if (c.rssi > -127) o["rssi"] = c.rssi;
  if (c.channel) o["ch"] = c.channel;
  o["first"] = c.firstMs;
  o["last"] = c.lastMs;
  o["frames"] = c.frames;
  o["probes"] = c.probes;
  o["wildcard"] = c.wildcard;
  JsonArray names = o["probed"].to<JsonArray>();
  for (uint8_t i = 0; i < c.probedCount; ++i) names.add(c.probed[i]);
}

// Sent in pages: the whole table in one reply (64 APs + 128 clients) needs
// far more RAM than is free with Bluetooth on, and a reply that doesn't fit
// comes out cut short (see docs/architecture-review.md). Positions 0-63 are
// the AP table, 64-191 the client table; the phone asks again with
// {from: next} until a reply has no "next".
constexpr size_t kPage = 16;

const char* listCmd(JsonVariantConst params, JsonObject out) {
  const uint32_t since = params["since"] | 0u;
  const size_t from = params["from"] | 0u;
  out["now"] = millis();
  out["evicted"] = evicted;
  out["listening"] = sniffer::running();
  JsonArray ap = out["aps"].to<JsonArray>();
  JsonArray cl = out["clients"].to<JsonArray>();
  size_t added = 0;
  for (size_t i = from; i < kMaxAps + kMaxClients; ++i) {
    const bool isAp = i < kMaxAps;
    const bool used = isAp ? aps[i].used : clients[i - kMaxAps].used;
    if (!used) continue;
    const uint32_t last = isAp ? aps[i].lastMs : clients[i - kMaxAps].lastMs;
    if (since != 0 && last <= since) continue;
    if (added == kPage) {
      out["next"] = i;
      break;
    }
    if (isAp) {
      fillApSummary(aps[i], ap.add<JsonObject>());
    } else {
      fillClient(clients[i - kMaxAps], cl.add<JsonObject>());
    }
    added++;
  }
  return nullptr;
}

// Beacon inspector: everything we know about one access point.
const char* apCmd(JsonVariantConst params, JsonObject out) {
  uint8_t bssid[6];
  if (!parseMac(params["bssid"] | "", bssid)) return "bssid must look like aa:bb:cc:dd:ee:ff";
  const Ap* a = findAp(bssid);
  if (!a) return "not heard (yet)";
  fillApSummary(*a, out);
  out["now"] = millis();
  out["ssid_len"] = a->ssidLen;
  out["rssi_best"] = a->rssiBest;
  out["beacons"] = a->beacons;
  out["interval_ms"] = static_cast<uint32_t>(a->intervalTu * 1024u / 1000u);
  out["pmf"] = a->pmfRequired ? "required" : a->pmfCapable ? "optional" : "off";
  out["wps"] = a->wps;
  out["max_mbps"] = a->maxRate / 2.0;
  JsonArray phy = out["phy"].to<JsonArray>();
  phy.add(a->maxRate > 22 ? "g" : "b");
  if (a->ht) phy.add("n");
  if (a->he) phy.add("ax");
  if (a->country[0]) out["country"] = a->country;
  if (oui::isLocallyAdministered(a->bssid) && !a->vendor[0]) out["rand"] = true;
  if (a->vendor[0]) out["vendor"] = a->vendor;
  trusted::fillNormal(a->bssid, out);  // a trusted radio: how it normally looks
  JsonArray cl = out["client_list"].to<JsonArray>();
  for (const Client& c : clients) {
    if (c.used && c.linked && memcmp(c.bssid, a->bssid, 6) == 0) {
      char m[18];
      macStr(c.mac, m);
      cl.add(m);
    }
  }
  return nullptr;
}

}  // namespace

void begin() {
  sniffer::addConsumer(onFrame);
  bus::registerCommand("devices.list", "Devices heard {since=0, from=0} (16 per page, then {from: next})", listCmd);
  bus::registerCommand("devices.ap", "Beacon inspector {bssid}", apCmd);
  bus::registerCommand("devices.clear", "Forget all devices heard",
                       [](JsonVariantConst, JsonObject) -> const char* {
                         clear();
                         LOGI("devices", "device list cleared");
                         return nullptr;
                       });
}

void clear() {
  memset(aps, 0, sizeof(aps));
  memset(clients, 0, sizeof(clients));
  evicted++;  // tells phones to fetch the whole list again
}

uint8_t channelOf(const uint8_t mac[6], bool& isAp) {
  if (const Ap* a = findAp(mac)) {
    isAp = true;
    return a->channel;
  }
  isAp = false;
  const Client* c = findClient(mac);
  if (!c) return 0;
  // A client sits on its access point's channel; that beats wherever it was
  // last heard probing (phones probe on every channel).
  if (c->linked) {
    if (const Ap* a = findAp(c->bssid)) {
      if (a->channel) return a->channel;
    }
  }
  return c->channel;
}

const Ap* findAccessPoint(const uint8_t bssid[6]) { return findAp(bssid); }

void forEachAp(const std::function<void(const Ap&)>& fn) {
  for (const Ap& a : aps) if (a.used) fn(a);
}

void histCollect(const std::function<void(hist::Rec&, uint16_t& slot)>& fn) {
  hist::Rec r;
  for (Ap& a : aps) {
    if (!a.used) continue;
    memset(&r, 0, sizeof(r));
    r.kind = hist::kAp;
    if (a.hidden) r.flags |= hist::kFlagHidden;
    if (a.wps) r.flags |= hist::kFlagWps;
    if (a.revealed != Reveal::None) r.flags |= hist::kFlagRevealed;
    memcpy(r.mac, a.bssid, 6);
    r.first = a.firstMs;
    r.last = a.lastMs;
    r.rssi = a.rssiBest;
    r.channel = a.channel;
    r.sec = a.sec;
    r.count = hist::clip16(a.beacons);
    hist::setName(r, a.ssid);
    fn(r, a.hist);
  }
  for (Client& c : clients) {
    if (!c.used) continue;
    memset(&r, 0, sizeof(r));
    r.kind = hist::kClient;
    if (c.linked) {
      r.flags |= hist::kFlagLinked;
      memcpy(r.link, c.bssid, 6);
    }
    if (c.mac[0] & 0x02) r.flags |= hist::kFlagRandom;
    memcpy(r.mac, c.mac, 6);
    r.first = c.firstMs;
    r.last = c.lastMs;
    r.rssi = c.rssi;
    r.channel = c.channel;
    r.count = hist::clip16(c.frames);
    if (c.probedCount) hist::setName(r, c.probed[0]);
    fn(r, c.hist);
  }
}

void counts(size_t& apCount, size_t& clientCount) {
  apCount = clientCount = 0;
  for (const Ap& a : aps) if (a.used) apCount++;
  for (const Client& c : clients) if (c.used) clientCount++;
}

uint16_t clientsOf(const uint8_t bssid[6]) {
  const Ap* a = findAp(bssid);
  return a ? clientCount(*a) : 0;
}

}  // namespace devices
