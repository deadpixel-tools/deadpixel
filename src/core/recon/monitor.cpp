// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/recon/monitor.h"

#include <WiFi.h>

#include "core/bus.h"
#include "core/config.h"
#include "core/log.h"
#include "core/radio.h"
#include "core/safe_text.h"
#include "core/recon/devices.h"
#include "core/recon/fingerprint.h"
#include "core/recon/hunt.h"
#include "core/recon/normal.h"
#include "core/recon/packet_monitor.h"
#include "core/recon/sniffer.h"
#include "core/recon/wifi_scanner.h"
#include "core/trusted.h"
#include "hal/board.h"
#include "transport/web_server.h"

namespace monitor {
namespace {

// ---------------------------------------------------------------------------
// Tuning. Written as plain numbers so they are easy to find and adjust.
// ---------------------------------------------------------------------------
// Deauth flood. A normal network sends a deauth now and then (a device
// leaving); an attack sends a steady stream. While sweeping, DeadPixel is on
// each channel for only ~250 ms about every 5 s, so two tests:
//  - burst: kDeauthBurst frames for one network within one second. Catches a
//    flood from a single short visit to its channel.
//  - total: kDeauthPerNetwork frames within kDeauthWindowMs. Catches slower
//    streams across several visits. (The window spans about three sweeps; a
//    5 s window used to miss slow floods, because two visits rarely fell
//    inside it.)
constexpr uint32_t kDeauthBurstMs = 1000;
constexpr uint16_t kDeauthBurst = 6;
constexpr uint32_t kDeauthWindowMs = 15000;
constexpr uint16_t kDeauthPerNetwork = 12;
// Many networks at once (spoofed, random addresses): total across all of them.
constexpr uint16_t kDeauthAnywhere = 40;
constexpr uint8_t kDeauthAnywhereNets = 4;
// Karma: one radio answering under this many different names within a minute.
constexpr uint32_t kKarmaWindowMs = 60000;
constexpr uint8_t kKarmaNames = 3;
// Twin / rogue / clone checks look at the device table every couple of
// seconds, comparing only networks heard in the last 30 s.
constexpr uint32_t kCheckEveryMs = 2000;
constexpr uint32_t kFreshMs = 30000;
// An alert stays "the same alert" while new evidence keeps arriving; after
// two quiet minutes, seeing it again raises a new one (and buzzes again).
constexpr uint32_t kQuietEndsMs = 120000;
// Fresh counts go to the phone at most this often per alert.
constexpr uint32_t kUpdateEveryMs = 2000;
// Monitor mode: how long to wait before restarting a stopped listener.
constexpr uint32_t kResumeAfterMs = 2000;

constexpr size_t kMaxAlerts = board::kMaxAlerts;  // board profile

enum class Kind : uint8_t {
  DeauthFlood, EvilTwin, RogueAp, HotspotClone, Karma, Tracker,
  // What changed (a trusted radio no longer looks like its normal).
  SecurityDown, SecurityUp, WpsOn, RadioChanged,
  NewLanDevice,  // a device not on "normal devices" joined your network
};
enum Severity : uint8_t { kInfo = 1, kWarn = 2, kHigh = 3 };

const char* kindName(Kind k) {
  switch (k) {
    case Kind::DeauthFlood: return "deauth_flood";
    case Kind::EvilTwin: return "evil_twin";
    case Kind::RogueAp: return "rogue_ap";
    case Kind::HotspotClone: return "hotspot_clone";
    case Kind::Karma: return "karma";
    case Kind::Tracker: return "tracker";
    case Kind::SecurityDown: return "security_down";
    case Kind::SecurityUp: return "security_up";
    case Kind::WpsOn: return "wps_on";
    case Kind::RadioChanged: return "radio_changed";
    case Kind::NewLanDevice: return "new_lan_device";
  }
  return "unknown";
}

const char* kindTitle(Kind k) {
  switch (k) {
    case Kind::DeauthFlood: return "Deauth flood";
    case Kind::EvilTwin: return "Possible evil twin";
    case Kind::RogueAp: return "Unknown radio using your network's name";
    case Kind::HotspotClone: return "Copy of DeadPixel's hotspot";
    case Kind::Karma: return "Karma-style fake access point";
    case Kind::Tracker: return "Tracker travelling with you";
    case Kind::SecurityDown: return "Your network's security got weaker";
    case Kind::SecurityUp: return "Your network's security changed (stronger)";
    case Kind::WpsOn: return "WPS switched on";
    case Kind::RadioChanged: return "Your router changed a setting";
    case Kind::NewLanDevice: return "New device on your network";
  }
  return "Alert";
}

const char* sevName(uint8_t s) { return s >= kHigh ? "high" : s == kWarn ? "warn" : "info"; }

struct Alert {
  bool used;
  uint16_t id;
  Kind kind;
  uint8_t sev;
  bool hasBssid;
  uint8_t bssid[6];
  char ssid[33];
  uint8_t ch;
  int8_t rssi;
  uint32_t first, last;
  uint32_t count;      // frames for a flood, names for karma, 1 otherwise
  uint32_t emittedMs;  // last time this alert went to the phones
  bool read;
  // Dismissed (or cleared) by you. Kept, out of sight, while the attack
  // carries on, so an ongoing flood doesn't re-alert the moment you dismiss
  // it; it comes back only after two quiet minutes.
  bool hidden;
  char note[128];      // one line of plain-English detail
  uint16_t hist;       // where its history record sits (core/history/hist_rec.h)
};

Alert alerts[kMaxAlerts];
uint16_t nextId = 1;

StatusLed* led = nullptr;
bool isArmed = false;
bool bootOn = false;
bool weStarted = false;  // monitor mode started the listener (so it may stop it)
uint32_t resumeAt = 0;
bool wasWaiting = false;  // told phones monitor mode is waiting for Bluetooth
uint32_t lastCheckMs = 0;
uint8_t ourMac[6];
char ourSsid[33];
bool demo = false;       // monitor.test is raising alerts
bool demoFresh = false;  // ...and its first alert must be a new one

// monitor.trace: a once-a-second line on the serial port comparing what the
// radio counted with what the detectors saw, for tuning and debugging.
bool trace = false;
uint32_t traceSeen = 0;       // deauth/disassoc frames the detector got
uint8_t traceLines = 0;       // per-frame lines printed this second
uint32_t lastTraceMs = 0;
sniffer::Counters tracePrev{};
uint32_t traceDiscardsPrev = 0;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
void macStr(const uint8_t* m, char out[18]) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}
bool isGroup(const uint8_t* m) { return m[0] & 0x01; }
bool isZero(const uint8_t* m) {
  for (int i = 0; i < 6; ++i) if (m[i]) return false;
  return true;
}

size_t unread() {
  size_t n = 0;
  for (const Alert& a : alerts) if (a.used && !a.hidden && !a.read) n++;
  return n;
}

void fillStatus(JsonObject o) {
  o["armed"] = isArmed;
  o["boot"] = bootOn;
  o["listening"] = sniffer::running();
  // On, but waiting because the Bluetooth scan has the radio (one radio
  // mode at a time on this board; see radio.h).
  const char* wait = radio::waitingFor();
  o["waiting"] = isArmed && !sniffer::running() && wait ? wait : "";
  size_t total = 0;
  for (const Alert& a : alerts) if (a.used && !a.hidden) total++;
  o["unread"] = unread();
  o["total"] = total;
  o["deauth_limit"] = kDeauthPerNetwork;
  o["deauth_window_s"] = kDeauthWindowMs / 1000;
  o["deauth_burst"] = kDeauthBurst;
}

void emitState() { bus::emit("monitor.state", fillStatus); }

void fillAlert(const Alert& a, JsonObject o) {
  o["id"] = a.id;
  o["kind"] = kindName(a.kind);
  o["title"] = kindTitle(a.kind);
  o["sev"] = sevName(a.sev);
  // The matching "explain this finding" entry in learn.json.
  char key[24];
  snprintf(key, sizeof(key), "find_%s", kindName(a.kind));
  o["learn"] = key;
  // ArduinoJson copies a char[] into the document, so `b` going out of
  // scope is fine; cppcheck thinks `o` still points at it.
  // cppcheck-suppress-begin invalidLifetime
  if (a.hasBssid) {
    char b[18];
    macStr(a.bssid, b);
    o["bssid"] = b;
  }
  if (a.ssid[0]) o["ssid"] = a.ssid;
  if (a.ch) o["ch"] = a.ch;
  if (a.rssi) o["rssi"] = a.rssi;
  o["first"] = a.first;
  o["last"] = a.last;
  // cppcheck-suppress-end invalidLifetime
  o["count"] = a.count;
  o["read"] = a.read;
  if (a.note[0]) o["note"] = a.note;
}

void emitAlert(const Alert& a, bool isUpdate) {
  bus::emit("monitor.alert", [&](JsonObject d) {
    fillAlert(a, d);
    d["now"] = millis();
    if (isUpdate) d["update"] = true;
  });
}

// Puts the LED back once every alert has been read.
void calmLed() {
  if (unread() || !led || led->pattern() != StatusLed::Pattern::Alert) return;
  led->setPattern(sniffer::running() ? StatusLed::Pattern::Busy : StatusLed::Pattern::Heartbeat);
}

// Sets an alert's note. While monitor.test runs, every note (including the
// updates a made-up flood sends after its first frames) keeps the DEMO label.
void setNote(Alert& a, const char* note) {
  if (!demo) {
    strlcpy(a.note, note, sizeof(a.note));
  } else {
    char n[sizeof(a.note) + 32];
    snprintf(n, sizeof(n), "DEMO, not real: %s", note);
    strlcpy(a.note, n, sizeof(a.note));
  }
  safe_text::trimTail(a.note);  // a long note may end mid-character (karma names)
}

// Raises an alert, or adds to the matching one if it is still going.
// `add` is how much to add to its count (0 = just "still there").
void raise(Kind kind, uint8_t sev, const uint8_t* bssid, const char* ssid, uint8_t ch, int8_t rssi,
           uint32_t add, const char* note) {
  const uint32_t now = millis();
  // Find the newest matching alert that is still going. (Each demo starts a
  // fresh alert instead, so the buzz and beep can be tried again.)
  Alert* match = nullptr;
  for (Alert& a : alerts) {
    if (demoFresh) break;
    if (!a.used || a.kind != kind || a.hasBssid != (bssid != nullptr)) continue;
    if (bssid && memcmp(a.bssid, bssid, 6) != 0) continue;
    if (now - a.last >= kQuietEndsMs) continue;  // that one is over
    if (!match || a.first > match->first) match = &a;
  }
  if (match) {
    Alert& a = *match;
    a.last = now;
    a.count += add;
    if (ssid && ssid[0]) strlcpy(a.ssid, ssid, sizeof(a.ssid));
    if (ch) a.ch = ch;
    if (rssi) a.rssi = rssi;
    if (note) setNote(a, note);
    if (sev > a.sev) a.sev = sev;
    if (add && !a.hidden && now - a.emittedMs >= kUpdateEveryMs) {
      a.emittedMs = now;
      emitAlert(a, true);
    }
    return;
  }

  // New alert: take a free slot, or replace the one quiet the longest.
  Alert* slot = nullptr;
  for (Alert& a : alerts) {
    if (!a.used) { slot = &a; break; }
    if (!slot || a.last < slot->last) slot = &a;
  }
  memset(slot, 0, sizeof(*slot));
  slot->used = true;
  slot->id = nextId++;
  if (!nextId) nextId = 1;
  slot->kind = kind;
  slot->sev = sev;
  if (bssid) {
    slot->hasBssid = true;
    memcpy(slot->bssid, bssid, 6);
  }
  if (ssid) strlcpy(slot->ssid, ssid, sizeof(slot->ssid));
  slot->ch = ch;
  slot->rssi = rssi;
  slot->first = slot->last = slot->emittedMs = now;
  slot->count = add ? add : 1;
  if (note) setNote(*slot, note);
  demoFresh = false;
  if (demo && !slot->ssid[0]) strlcpy(slot->ssid, "Demo network", sizeof(slot->ssid));

  char b[18] = "-";
  if (bssid) macStr(bssid, b);
  LOGW("monitor", "ALERT %s: %s \"%s\" ch %u", kindTitle(kind), b, slot->ssid, ch);
  emitAlert(*slot, false);
  if (led) led->setPattern(StatusLed::Pattern::Alert);
  emitState();
}

// ---------------------------------------------------------------------------
// Deauth / disassociation flood
// ---------------------------------------------------------------------------
struct DeauthTrack {
  bool used;
  uint8_t bssid[6];
  uint32_t start;   // window start
  uint16_t n;       // frames in this window
  uint16_t reported;  // ...of which already added to an alert
  uint32_t burstStart;
  uint16_t burstN;  // frames in the current one-second burst
  bool broadcast;   // some were addressed to everyone
  uint8_t target[6];
  uint16_t reason;
  uint8_t ch;
  int8_t rssi;
};
DeauthTrack tracks[12];
uint32_t anyStart = 0;
uint16_t anyN = 0;

void onDeauth(const sniffer::Frame& f) {
  const uint8_t* a1 = f.data + 4;   // receiver
  const uint8_t* a2 = f.data + 10;  // sender (often forged)
  const uint8_t* a3 = f.data + 16;  // network (BSSID)
  const uint8_t* net = (isGroup(a3) || isZero(a3)) ? a2 : a3;
  const uint32_t now = f.ms;
  if (trace) {
    traceSeen++;
    if (traceLines < 6) {
      traceLines++;
      char m1[18], m2[18], m3[18];
      macStr(a1, m1); macStr(a2, m2); macStr(a3, m3);
      Serial.printf("[trace] %lu %s ch%u %d dBm to %s from %s bssid %s age %lu ms\n",
                    (unsigned long)now, f.subtype == sniffer::kDeauth ? "deauth" : "disassoc",
                    f.channel, f.rssi, m1, m2, m3, (unsigned long)(millis() - now));
    }
  }

  DeauthTrack* t = nullptr;
  for (DeauthTrack& x : tracks) {
    if (x.used && memcmp(x.bssid, net, 6) == 0) { t = &x; break; }
  }
  if (!t) {
    for (DeauthTrack& x : tracks) {
      if (!x.used) { t = &x; break; }
      if (!t || x.start < t->start) t = &x;
    }
    memset(t, 0, sizeof(*t));
    t->used = true;
    memcpy(t->bssid, net, 6);
    t->start = t->burstStart = now;
  }
  if (now - t->start > kDeauthWindowMs) {
    t->start = now;
    t->n = 0;
    t->reported = 0;
    t->broadcast = false;
  }
  if (now - t->burstStart > kDeauthBurstMs) {
    t->burstStart = now;
    t->burstN = 0;
  }
  t->n++;
  t->burstN++;
  if (isGroup(a1)) t->broadcast = true;
  else memcpy(t->target, a1, 6);
  // Body: a 2-byte reason code saying why (forged, so it means little).
  if (f.captured >= 26) t->reason = f.data[24] | (f.data[25] << 8);
  t->ch = f.channel;
  t->rssi = f.rssi;

  if (t->n >= kDeauthPerNetwork || t->burstN >= kDeauthBurst) {
    // DeadPixel never hears its own transmissions, so a deauth carrying our
    // hotspot's address was forged by someone else.
    const bool ours = memcmp(net, ourMac, 6) == 0;
    const devices::Ap* ap = devices::findAccessPoint(net);
    const char* ssid = ours ? ourSsid : ap ? ap->ssid : "";
    char note[128];
    if (t->broadcast) {
      snprintf(note, sizeof(note), "%ssent to every device on the network, reason code %u",
               ours ? "DeadPixel's own hotspot; " : "", t->reason);
    } else {
      char m[18];
      macStr(t->target, m);
      snprintf(note, sizeof(note), "%saimed at %s, reason code %u",
               ours ? "DeadPixel's own hotspot; " : "", m, t->reason);
    }
    // Add every frame of this window not counted yet (all of them, the
    // first time), so the alert's count matches what was heard.
    raise(Kind::DeauthFlood, kHigh, net, ssid, t->ch, t->rssi, t->n - t->reported, note);
    t->reported = t->n;
  }

  // Floods that forge a different network address on every frame.
  if (now - anyStart > kDeauthWindowMs) {
    anyStart = now;
    anyN = 0;
  }
  if (++anyN >= kDeauthAnywhere) {
    uint8_t nets = 0;
    for (const DeauthTrack& x : tracks) {
      if (x.used && x.n && now - x.start <= kDeauthWindowMs) nets++;
    }
    if (nets >= kDeauthAnywhereNets) {
      char note[128];
      snprintf(note, sizeof(note), "%u networks at once, probably forged addresses", nets);
      raise(Kind::DeauthFlood, kHigh, nullptr, "", f.channel, f.rssi,
            anyN == kDeauthAnywhere ? anyN : 1, note);
    }
  }
}

// ---------------------------------------------------------------------------
// Karma: one radio answering probe requests under many names
// ---------------------------------------------------------------------------
struct KarmaTrack {
  bool used;
  uint8_t bssid[6];
  uint32_t start;
  uint8_t n;  // distinct names this window
  uint8_t next;
  char names[kKarmaNames][33];
};
KarmaTrack karma[8];

void onProbeResponse(const sniffer::Frame& f) {
  const uint8_t* bssid = f.data + 16;
  if (isGroup(bssid) || isZero(bssid)) return;
  // Body: timestamp(8) interval(2) capability(2), then elements. The SSID
  // element (id 0) comes first.
  const uint8_t* p = f.data + 24 + 12;
  const uint8_t* end = f.data + f.captured;
  if (p + 2 > end || p[0] != 0) return;
  const uint8_t len = p[1] > 32 ? 32 : p[1];
  if (p + 2 + len > end || len == 0) return;
  char name[33];
  safe_text::copy(name, sizeof(name), p + 2, len);  // phone-safe text
  if (!name[0]) return;  // a hidden network's blank name

  KarmaTrack* t = nullptr;
  for (KarmaTrack& x : karma) {
    if (x.used && memcmp(x.bssid, bssid, 6) == 0) { t = &x; break; }
  }
  if (!t) {
    for (KarmaTrack& x : karma) {
      if (!x.used) { t = &x; break; }
      if (!t || x.start < t->start) t = &x;
    }
    memset(t, 0, sizeof(*t));
    t->used = true;
    memcpy(t->bssid, bssid, 6);
    t->start = f.ms;
  }
  if (f.ms - t->start > kKarmaWindowMs) {
    t->start = f.ms;
    t->n = 0;
    t->next = 0;
  }
  const uint8_t kept = t->n < kKarmaNames ? t->n : kKarmaNames;
  for (uint8_t i = 0; i < kept; ++i) {
    if (strcmp(t->names[i], name) == 0) return;  // same name again: normal
  }
  strlcpy(t->names[t->next], name, 33);
  t->next = (t->next + 1) % kKarmaNames;
  if (t->n < 255) t->n++;

  if (t->n >= kKarmaNames) {
    char note[128];
    snprintf(note, sizeof(note), "answered as \"%s\", \"%s\" and \"%s\"", t->names[0], t->names[1],
             t->names[2]);
    raise(Kind::Karma, kHigh, bssid, name, f.channel, f.rssi, 1, note);
  }
}

// The sniffer consumer: runs in loop() for every queued frame.
void onFrame(const sniffer::Frame& f) {
  if (f.kind != sniffer::Kind::Mgmt || f.captured < 24) return;
  switch (f.subtype) {
    case sniffer::kDeauth:
    case sniffer::kDisassoc:
      onDeauth(f);  // includes our own hotspot: forged frames carry its address
      break;
    case sniffer::kProbeResp:
      if (!f.own) onProbeResponse(f);
      break;
    case sniffer::kBeacon:
      // A beacon carrying our hotspot's own address: we never hear our own
      // transmissions, so this is someone copying DeadPixel exactly.
      if (f.own && memcmp(f.data + 10, ourMac, 6) == 0) {
        raise(Kind::HotspotClone, kHigh, ourMac, ourSsid, f.channel, f.rssi, 0,
              "copies DeadPixel's name AND its address");
      }
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------------------
// Twin / rogue / clone: compare the networks in the device table
// ---------------------------------------------------------------------------
bool weak(const devices::Ap& a) { return a.sec == 0 || a.sec == devices::kSecWep; }
bool strong(const devices::Ap& a) {
  // OWE alone is left out: an "Enhanced Open" network legitimately pairs an
  // open radio with an OWE one under the same name (transition mode).
  return a.sec & (devices::kSecWpa | devices::kSecWpa2 | devices::kSecWpa3 | devices::kSecEnterprise);
}

const char* secWord(const devices::Ap& a) {
  if (a.sec & devices::kSecEnterprise) return "Enterprise";
  if (a.sec & devices::kSecWpa3) return "WPA3";
  if (a.sec & devices::kSecWpa2) return "WPA2";
  return "WPA";
}

void check() {
  const uint32_t now = millis();
  devices::forEachAp([&](const devices::Ap& a) {
    if (now - a.lastMs > kFreshMs || !a.ssid[0]) return;

    if (strcmp(a.ssid, ourSsid) == 0) {
      raise(Kind::HotspotClone, kHigh, a.bssid, a.ssid, a.channel, a.rssi, 0,
            "another radio broadcasting DeadPixel's hotspot name");
    }

    if (trusted::hasSsid(a.ssid) && !trusted::hasBssid(a.bssid)) {
      const bool sibling = trusted::sameMaker(a.ssid, a.bssid);
      raise(Kind::RogueAp, sibling ? kInfo : kWarn, a.bssid, a.ssid, a.channel, a.rssi, 0,
            sibling ? "not a radio you trusted, but same maker as yours: maybe another radio of your router"
                    : "not a radio you trusted, and a different maker from yours");
    }

    if (weak(a)) {
      const devices::Ap* real = nullptr;
      devices::forEachAp([&](const devices::Ap& b) {
        if (real || &b == &a || now - b.lastMs > kFreshMs) return;
        if (strcmp(a.ssid, b.ssid) == 0 && strong(b)) real = &b;
      });
      if (real) {
        char m[18], note[128];
        macStr(real->bssid, m);
        snprintf(note, sizeof(note), "%s copy of a %s network (the protected one is %s)",
                 a.sec ? "WEP" : "open", secWord(*real), m);
        raise(Kind::EvilTwin, kHigh, a.bssid, a.ssid, a.channel, a.rssi, 0, note);
      }
    }
  });
}

// ---------------------------------------------------------------------------
// What changed: trusted radios compared with how they normally look
// (docs/what-changed.md). The device table keeps "seen now" fresh from
// beacons (3 in a row); here we only compare. Nothing is sent.
// ---------------------------------------------------------------------------
void checkChanges(uint32_t now) {
  for (size_t i = 0; i < trusted::size(); ++i) {
    trusted::Watch w;
    if (!trusted::watch(i, w)) break;
    if (!fp::valid(w.normal) || !fp::valid(w.seen) || now - w.seenMs > kFreshMs) continue;
    const uint8_t diff = fp::compare(w.normal, w.seen);
    if (!diff) continue;
    const devices::Ap* ap = devices::findAccessPoint(w.bssid);
    const int8_t rssi = ap ? ap->rssi : 0;
    char note[128];
    if (diff & fp::kSecDown) {
      fp::describe(fp::kSecDown, w.normal, w.seen, note, sizeof(note));
      raise(Kind::SecurityDown, kWarn, w.bssid, w.ssid, w.seen.channel, rssi, 0, note);
    }
    if (diff & fp::kSecUp) {
      fp::describe(fp::kSecUp, w.normal, w.seen, note, sizeof(note));
      raise(Kind::SecurityUp, kInfo, w.bssid, w.ssid, w.seen.channel, rssi, 0, note);
    }
    if (diff & fp::kWpsOn) {
      fp::describe(fp::kWpsOn, w.normal, w.seen, note, sizeof(note));
      raise(Kind::WpsOn, kWarn, w.bssid, w.ssid, w.seen.channel, rssi, 0, note);
    }
    if (diff & (fp::kChannel | fp::kCountry)) {
      fp::describe((diff & fp::kChannel) ? fp::kChannel : fp::kCountry, w.normal, w.seen, note, sizeof(note));
      raise(Kind::RadioChanged, kInfo, w.bssid, w.ssid, w.seen.channel, rssi, 0, note);
    }
  }
}

// ---------------------------------------------------------------------------
// Monitor mode
// ---------------------------------------------------------------------------
void startListening() {
  // On a network (one radio mode at a time): stay armed and wait.
  if (const char* wait = radio::waitingFor()) {
    if (strcmp(wait, "network") == 0) return;
  }
  sniffer::Config c;  // sweep every channel, default dwell
  if (const char* err = sniffer::start(c)) {
    LOGW("monitor", "could not start listening: %s", err);
    return;
  }
  weStarted = true;
  if (led && led->pattern() != StatusLed::Pattern::Alert) led->setPattern(StatusLed::Pattern::Busy);
  packet_monitor::announceState();
  emitState();
}

const char* startCmd(JsonVariantConst params, JsonObject out) {
  if (params["boot"].is<bool>()) {
    bootOn = params["boot"].as<bool>();
    config::setMonitorOnBoot(bootOn);
  }
  if (!isArmed) LOGI("monitor", "monitor mode on");
  isArmed = true;
  resumeAt = 0;
  // Switching monitor mode on is a request to listen: on a one-at-a-time
  // board the Bluetooth scan gives way. On a network it waits instead
  // (startListening() returns; monitor.status says waiting: "network").
  const char* paused = radio::makeRoom(radio::User::Listen);
  if (!sniffer::running() && !wifi_scanner::running()) startListening();
  emitState();
  fillStatus(out);
  if (paused) out["paused"] = paused;
  return nullptr;
}

const char* stopCmd(JsonVariantConst, JsonObject out) {
  if (isArmed) LOGI("monitor", "monitor mode off");
  isArmed = false;
  resumeAt = 0;
  // Only stop a listener monitor mode started; leave Hunt mode alone.
  if (weStarted && sniffer::running() && !hunt::active()) {
    sniffer::stop();
    if (led && led->pattern() == StatusLed::Pattern::Busy) led->setPattern(StatusLed::Pattern::Heartbeat);
    packet_monitor::announceState();
  }
  weStarted = false;
  emitState();
  fillStatus(out);
  return nullptr;
}

// ---------------------------------------------------------------------------
// monitor.test: demo alerts, so the alert screens, buzz and beep can be tried
// without a real attack. Nothing is transmitted: the deauth and karma demos
// hand made-up frames straight to the detectors (which also checks that they
// work), the others raise their alert directly. Demo alerts say so.
// ---------------------------------------------------------------------------
void fakeMgmt(sniffer::Frame& f, uint8_t subtype, const uint8_t* a1, const uint8_t* a2,
              const uint8_t* a3) {
  memset(&f, 0, sizeof(f));
  f.ms = millis();
  f.rssi = -48;
  f.channel = sniffer::homeChannel();
  f.kind = sniffer::Kind::Mgmt;
  f.subtype = subtype;
  f.data[0] = subtype << 4;  // frame control: management, this subtype
  memcpy(f.data + 4, a1, 6);
  memcpy(f.data + 10, a2, 6);
  memcpy(f.data + 16, a3, 6);
  f.captured = f.length = 24;
}

const char* testCmd(JsonVariantConst params, JsonObject out) {
  const char* kind = params["kind"] | "deauth_flood";
  // Made-up, "locally administered" addresses that no real maker uses.
  uint8_t fake[6] = {0x02, 0xde, 0xad, 0x00, 0x00, 0x01};
  const uint8_t everyone[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  static sniffer::Frame f;  // big: keep it off the stack
  demo = demoFresh = true;
  if (strcmp(kind, "deauth_flood") == 0) {
    for (uint16_t i = 0; i < kDeauthPerNetwork; ++i) {
      fakeMgmt(f, sniffer::kDeauth, everyone, fake, fake);
      f.data[24] = 7;  // reason 7: "class 3 frame from a non-associated station"
      f.captured = f.length = 26;
      onFrame(f);
    }
  } else if (strcmp(kind, "karma") == 0) {
    fake[5] = 2;
    const char* names[] = {"CoffeeShop WiFi", "Airport_Free", "HomeNet-5G"};
    const uint8_t phone[6] = {0x02, 0xde, 0xad, 0x00, 0x00, 0x99};
    for (const char* n : names) {
      fakeMgmt(f, sniffer::kProbeResp, phone, fake, fake);
      uint8_t* p = f.data + 24 + 12;  // after timestamp, interval, capability
      const uint8_t len = strlen(n);
      p[0] = 0;  // SSID element
      p[1] = len;
      memcpy(p + 2, n, len);
      f.captured = f.length = 24 + 12 + 2 + len;
      onFrame(f);
    }
  } else if (strcmp(kind, "evil_twin") == 0) {
    fake[5] = 3;
    raise(Kind::EvilTwin, kHigh, fake, "", sniffer::homeChannel(), -52, 0,
          "open copy of a WPA2 network (the protected one is 02:de:ad:00:00:04)");
  } else if (strcmp(kind, "rogue_ap") == 0) {
    fake[5] = 5;
    raise(Kind::RogueAp, kWarn, fake, "", sniffer::homeChannel(), -60, 0,
          "not a radio you trusted, and a different maker from yours");
  } else if (strcmp(kind, "hotspot_clone") == 0) {
    fake[5] = 6;
    raise(Kind::HotspotClone, kHigh, fake, "", sniffer::homeChannel(), -40, 0,
          "another radio broadcasting DeadPixel's hotspot name");
  } else if (strcmp(kind, "security_down") == 0) {
    fake[5] = 7;
    raise(Kind::SecurityDown, kWarn, fake, "", sniffer::homeChannel(), -45, 0,
          "security dropped from WPA3 to WPA2/WPA3");
  } else if (strcmp(kind, "security_up") == 0) {
    fake[5] = 8;
    raise(Kind::SecurityUp, kInfo, fake, "", sniffer::homeChannel(), -45, 0,
          "security went up from WPA2 to WPA2/WPA3");
  } else if (strcmp(kind, "wps_on") == 0) {
    fake[5] = 9;
    raise(Kind::WpsOn, kWarn, fake, "", sniffer::homeChannel(), -45, 0,
          "WPS (push-button connect) was off and is now on");
  } else if (strcmp(kind, "radio_changed") == 0) {
    fake[5] = 10;
    raise(Kind::RadioChanged, kInfo, fake, "", sniffer::homeChannel(), -45, 0,
          "moved from channel 6 to 11. Routers on \"auto channel\" do this by themselves");
  } else if (strcmp(kind, "new_lan_device") == 0) {
    fake[5] = 11;
    raise(Kind::NewLanDevice, kInfo, fake, "", 0, 0, 0,
          "a private (randomised) address: often your own phone or laptop after it changed address");
  } else {
    demo = demoFresh = false;
    return "kind must be deauth_flood, evil_twin, rogue_ap, hotspot_clone, karma, "
           "security_down, security_up, wps_on, radio_changed or new_lan_device";
  }
  demo = false;
  out["kind"] = kind;
  return nullptr;
}

}  // namespace

void begin(StatusLed& statusLed) {
  led = &statusLed;
  WiFi.softAPmacAddress(ourMac);
  strlcpy(ourSsid, WiFi.softAPSSID().c_str(), sizeof(ourSsid));
  sniffer::addConsumer(onFrame);

  bus::registerCommand("monitor.start", "Monitor mode on {boot?}", startCmd);
  bus::registerCommand("monitor.stop", "Monitor mode off", stopCmd);
  bus::registerCommand("monitor.boot", "Start monitor mode on power-up {on}",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         if (!params["on"].is<bool>()) return "on must be true or false";
                         bootOn = params["on"].as<bool>();
                         config::setMonitorOnBoot(bootOn);
                         LOGI("monitor", "start on power-up: %s", bootOn ? "yes" : "no");
                         emitState();
                         fillStatus(out);
                         return nullptr;
                       });
  bus::registerCommand("monitor.test",
                       "Demo alert, nothing transmitted {kind=deauth_flood|evil_twin|rogue_ap|hotspot_clone|karma|"
                       "security_down|security_up|wps_on|radio_changed|new_lan_device}",
                       testCmd);
  bus::registerCommand("monitor.trace", "Serial-port diagnostics for the deauth detector {on}",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         trace = params["on"] | !trace;
                         sniffer::snapshot(tracePrev);
                         traceDiscardsPrev = web_server::discards();
                         traceSeen = 0;
                         out["on"] = trace;
                         return nullptr;
                       });
  bus::registerCommand("monitor.status", "Monitor mode state",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         fillStatus(out);
                         return nullptr;
                       });
  bus::registerCommand("monitor.alerts", "Alerts, newest first",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         out["now"] = millis();
                         JsonArray arr = out["alerts"].to<JsonArray>();
                         // Newest first: repeatedly pick the next-highest id.
                         bool done[kMaxAlerts] = {};
                         for (size_t k = 0; k < kMaxAlerts; ++k) {
                           int best = -1;
                           for (size_t i = 0; i < kMaxAlerts; ++i) {
                             if (!alerts[i].used || alerts[i].hidden || done[i]) continue;
                             if (best < 0 || alerts[i].first > alerts[best].first) best = i;
                           }
                           if (best < 0) break;
                           done[best] = true;
                           fillAlert(alerts[best], arr.add<JsonObject>());
                         }
                         return nullptr;
                       });
  bus::registerCommand("monitor.ack", "Mark all alerts read",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         for (Alert& a : alerts) a.read = true;
                         calmLed();
                         emitState();
                         fillStatus(out);
                         return nullptr;
                       });
  bus::registerCommand("monitor.dismiss", "Hide one alert {id}",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         const uint16_t id = params["id"] | 0;
                         for (Alert& a : alerts) {
                           if (a.used && a.id == id) a.hidden = a.read = true;
                         }
                         calmLed();
                         emitState();
                         fillStatus(out);
                         return nullptr;
                       });
  bus::registerCommand("monitor.clear", "Hide all alerts",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         for (Alert& a : alerts) a.hidden = a.read = true;
                         calmLed();
                         emitState();
                         fillStatus(out);
                         return nullptr;
                       });

  bootOn = config::monitorOnBoot();
  if (bootOn) {
    isArmed = true;
    resumeAt = millis() + 3000;  // let the hotspot settle first
    LOGI("monitor", "monitor mode on at power-up");
  }
}

bool armed() { return isArmed; }

void trackerAlert(const uint8_t addr[6], const char* label, int8_t rssi, uint32_t minutes) {
  char note[128];
  snprintf(note, sizeof(note),
           "%s away from its owner, near you for %lu min. "
           "If you have been moving, check your things.",
           label, static_cast<unsigned long>(minutes));
  // The "ssid" slot carries what it is; ch 0 = Bluetooth, not a WiFi channel.
  raise(Kind::Tracker, kWarn, addr, label, 0, rssi, 0, note);
}

void newLanDevice(const uint8_t mac[6], const char* ssid, const char* note) {
  // ch 0: a device on the joined network, not a WiFi channel; the "bssid"
  // slot carries its MAC. One alert per device while it stays.
  raise(Kind::NewLanDevice, kInfo, mac, ssid, 0, 0, 0, note);
}

void clearAll() {
  memset(alerts, 0, sizeof(alerts));
  memset(tracks, 0, sizeof(tracks));
  memset(karma, 0, sizeof(karma));
  anyN = 0;
  if (led && led->pattern() == StatusLed::Pattern::Alert) {
    led->setPattern(sniffer::running() ? StatusLed::Pattern::Busy : StatusLed::Pattern::Heartbeat);
  }
  emitState();
}

size_t unreadCount() { return unread(); }

size_t alertsNaming(const char* ssid) {
  if (!ssid || !ssid[0]) return 0;
  size_t n = 0;
  for (const Alert& a : alerts) {
    if (!a.used) continue;
    if (a.kind != Kind::EvilTwin && a.kind != Kind::RogueAp && a.kind != Kind::Karma) continue;
    if (strcmp(a.ssid, ssid) == 0) ++n;
  }
  return n;
}

uint16_t newestId() {
  const Alert* best = nullptr;
  for (const Alert& a : alerts) {
    if (a.used && !a.hidden && (!best || a.first > best->first)) best = &a;
  }
  return best ? best->id : 0;
}

void update() {
  const uint32_t now = millis();
  if (trace && now - lastTraceMs >= 1000) {
    lastTraceMs = now;
    sniffer::Counters c;
    sniffer::snapshot(c);
    const uint32_t radio = (c.mgmt[sniffer::kDeauth] + c.mgmt[sniffer::kDisassoc]) -
                           (tracePrev.mgmt[sniffer::kDeauth] + tracePrev.mgmt[sniffer::kDisassoc]);
    const uint32_t disc = web_server::discards();
    Serial.printf("[trace] %lu radio=%lu detector=%lu queue_drops=%lu ws_discards=%lu listening=%d\n",
                  (unsigned long)now, (unsigned long)radio, (unsigned long)traceSeen,
                  (unsigned long)(c.queueDrops - tracePrev.queueDrops),
                  (unsigned long)(disc - traceDiscardsPrev), sniffer::running());
    tracePrev = c;
    traceDiscardsPrev = disc;
    traceSeen = 0;
    traceLines = 0;
  }
  if (now - lastCheckMs >= kCheckEveryMs) {
    lastCheckMs = now;
    if (sniffer::running()) {  // only compare fresh data
      check();
      checkChanges(now);
      normal::check(now);  // new networks nearby (a counter, not an alert)
    }
  }

  if (!isArmed) return;
  // Keep the listener going. A WiFi scan borrows the radio for a few
  // seconds; once it finishes (or anything else stops the listener), resume.
  if (sniffer::running() || wifi_scanner::running()) {
    resumeAt = 0;
    wasWaiting = false;
    return;
  }
  // One radio mode at a time: while the Bluetooth scan runs, wait (and
  // tell phones once), then resume when it stops.
  if (const char* wait = radio::waitingFor()) {
    resumeAt = 0;
    if (!wasWaiting) {
      wasWaiting = true;
      LOGI("monitor", "monitor mode waiting: %s has the radio",
           strcmp(wait, "network") == 0 ? "the joined network" : "Bluetooth scan");
      emitState();
    }
    return;
  }
  wasWaiting = false;
  if (!resumeAt) {
    resumeAt = now + kResumeAfterMs;
    return;
  }
  if ((int32_t)(now - resumeAt) < 0) return;
  resumeAt = 0;
  startListening();
}

namespace {
void fillView(const Alert& a, AlertView& out) {
  out.id = a.id;
  out.kind = kindName(a.kind);
  out.title = kindTitle(a.kind);
  out.sev = a.sev;
  out.read = a.read;
  out.ssid = a.ssid;
  out.ch = a.ch;
  out.first = a.first;
  out.last = a.last;
  out.count = a.count;
  out.note = a.note;
}
}  // namespace

size_t shownCount() {
  size_t n = 0;
  for (const Alert& a : alerts) {
    if (a.used && !a.hidden) n++;
  }
  return n;
}

bool shownAt(size_t i, AlertView& out) {
  // The i-th newest: the alert with exactly i shown alerts newer than it
  // (ties broken by id). 20 x 20 compares at most.
  for (const Alert& a : alerts) {
    if (!a.used || a.hidden) continue;
    size_t newer = 0;
    for (const Alert& b : alerts) {
      if (!b.used || b.hidden || &a == &b) continue;
      if (b.first > a.first || (b.first == a.first && b.id > a.id)) newer++;
    }
    if (newer == i) {
      fillView(a, out);
      return true;
    }
  }
  return false;
}

void histCollect(const std::function<void(hist::Rec&, uint16_t& slot)>& fn) {
  hist::Rec r;
  for (Alert& a : alerts) {
    if (!a.used) continue;
    memset(&r, 0, sizeof(r));
    r.kind = hist::kAlert;
    if (a.read) r.flags |= hist::kFlagRead;
    if (a.hasBssid) memcpy(r.mac, a.bssid, 6);
    r.first = a.first;
    r.last = a.last;
    r.rssi = a.rssi;
    r.channel = a.ch;
    r.sec = a.sev;
    r.extra = static_cast<uint8_t>(a.kind);
    r.count = hist::clip16(a.count);
    hist::setName(r, a.ssid);
    fn(r, a.hist);
  }
}

const char* kindNameOf(uint8_t kind) {
  // kindName's switch has no default, so a number past the last kind (an old
  // record, or a kind added later) falls through to "unknown". No upper bound
  // here to forget when a kind is added.
  const char* n = kindName(static_cast<Kind>(kind));
  return strcmp(n, "unknown") == 0 ? "" : n;
}

bool findAlert(uint16_t id, AlertView& out) {
  for (const Alert& a : alerts) {
    if (a.used && !a.hidden && a.id == id) {
      fillView(a, out);
      return true;
    }
  }
  return false;
}

}  // namespace monitor
