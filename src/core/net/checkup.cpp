// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/net/checkup.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <string.h>

#include <new>

#include "core/bus.h"
#include "core/config.h"
#include "core/log.h"
#include "core/net/checkup_rules.h"
#include "core/net/lan_watch.h"
#include "core/net/net_probe.h"
#include "core/net/probe_parse.h"
#include "core/net/station.h"
#include "core/net/upnp_parse.h"
#include "core/recon/demo.h"
#include "core/recon/monitor.h"
#include "core/recon/wifi_scanner.h"
#include "core/safe_text.h"
#include "hal/board.h"

namespace checkup {
namespace {

// A WiFi scan older than this doesn't say much about the channel any more.
constexpr uint32_t kScanFreshMs = 10UL * 60UL * 1000UL;

// One saved permission: "I own this network or have permission to test it".
struct Consent {
  char ssid[33];
  uint8_t bssid[6];
};

Consent consents[kMaxConsents];
size_t consentCount = 0;
Preferences prefs;
bool prefsOk = false;
constexpr const char* kNamespace = "dp_chk";
constexpr const char* kKey = "all";

void load() {
  consentCount = 0;
  if (!prefsOk) return;
  const size_t len = prefs.getBytesLength(kKey);
  // A blob of the wrong size (another firmware's layout) is ignored, not
  // half-read.
  if (len == 0 || len % sizeof(Consent) != 0 || len > sizeof(consents)) return;
  prefs.getBytes(kKey, consents, len);
  consentCount = len / sizeof(Consent);
  for (size_t i = 0; i < consentCount; ++i) consents[i].ssid[sizeof(consents[i].ssid) - 1] = '\0';
}

bool save() {
  if (!prefsOk) return false;
  // putBytes() refuses zero bytes, so an empty list removes the key.
  if (consentCount == 0) return prefs.remove(kKey) || !prefs.isKey(kKey);
  return prefs.putBytes(kKey, consents, consentCount * sizeof(Consent)) == consentCount * sizeof(Consent);
}

// --- Part B, step 1: the device sweep -----------------------------------------
// Asks every address in the board's own subnet (at most a /24) "who has this
// address?" (ARP), one question every chk::kSweepGapMs, then asks the quiet
// ones once more. Answers are collected by lan_watch.h and show up in the
// Network tab's device list. The gate (switch + permission for THIS network,
// not demo mode, still joined) is checked again before every question, so
// switching off, taking permission back or leaving stops it at once.
enum class Phase : uint8_t { Idle, Ask, Settle1, AskAgain, Settle2, Names, Ports, Upnp };

struct Sweep {
  Phase phase = Phase::Idle;
  chk::SweepRange range;
  uint32_t ownIp = 0;     // host order
  uint32_t next = 0;      // next address to ask, host order
  uint32_t nextAtMs = 0;
  uint32_t startedMs = 0;
  uint32_t progressAtMs = 0;
  uint16_t sent = 0;
  uint16_t total = 0;     // addresses in range, minus the board's own
  // One-shot name questions after the sweep (mDNS, SSDP): their UDP
  // handles while we wait for answers, then closed.
  int nameFd[2] = {-1, -1};
  bool namesAsked = false;
  uint32_t namesUntilMs = 0;
};
Sweep sweep;
constexpr uint32_t kProgressEveryMs = 1000;
// How long the one-shot name questions get for their answers (SSDP's MX 2
// spreads them over 2 s).
constexpr uint32_t kNamesWaitMs = 3000;

void closeNames() {
  for (int& fd : sweep.nameFd) {
    if (fd >= 0) net_probe::udpClose(fd);
    fd = -1;
  }
}

// --- Part B, step 2: the port check ------------------------------------------
// For every device found, try the short fixed list in chk::kPorts: open a
// TCP connection and close it again straight away (net_probe::tcpOpen /
// tcpClose). At most chk::kMaxInFlight open at once, a new one at most
// every chk::kSweepGapMs, each given chk::kConnectTimeoutMs to answer.
// On an open door the board may stay a moment to read what it says
// (probe_parse.h): FTP / SSH / Telnet are only listened to; web ports
// 80 / 8080 get the one fixed "GET /" (net_probe::pageAsk). Nothing else is
// ever sent. The gate is re-checked before every step (update()).
constexpr size_t kMaxTargets = board::kMaxLanHosts;
constexpr size_t kMaxOpen = 64;   // open ports remembered (results list)
constexpr size_t kPortPage = 16;

// What a slot is doing: waiting for the connection, then (on an open
// door with something to say) listening for a banner or reading the
// answer to the one "GET /".
enum Stage : uint8_t { kConnecting = 0, kBanner = 1, kPage = 2 };

struct Slot {
  int fd = -1;
  uint32_t ip = 0;
  uint16_t port = 0;
  uint32_t startedMs = 0;
  uint8_t stage = kConnecting;
  int16_t idx = -1;  // its entry in openList once open
  uint16_t got = 0;  // banner bytes so far
};

// Reading space per slot, only while a port check runs (~1.6 KB).
struct Scratch {
  uint8_t banner[probe::kBannerBytes] = {};
  probe::HttpScanner http;
};

// What an open door said about itself, one per openList entry. Allocated
// with the first port check (~2.8 KB), freed when the board leaves.
enum TextKind : uint8_t { kNoText = 0, kBannerText, kTitleText, kServerText };
struct PortExtra {
  char text[probe::kTextLen];
  uint8_t kind;     // TextKind
  uint8_t finding;  // probe::Finding
  bool camHint;     // its banner / page says "camera"
};

struct OpenPort {
  uint32_t ip;  // host order
  uint16_t port;
  uint8_t sev;  // chk::Sev
};

struct PortCheck {
  bool wanted = false;      // run after the sweep (start {ports: true})
  uint32_t targets[kMaxTargets];
  uint16_t targetCount = 0;
  uint16_t host = 0;        // next target to open
  uint8_t port = 0;         // next index into chk::kPorts
  uint16_t checked = 0;     // connections finished
  uint16_t total = 0;
  uint32_t gateway = 0;     // host order, 0 = unknown
  Slot slots[chk::kMaxInFlight];
};
PortCheck ports;
OpenPort openList[kMaxOpen];
PortExtra* extras = nullptr;  // kMaxOpen, parallel to openList
Scratch* scratch = nullptr;   // chk::kMaxInFlight, while the port check runs
size_t foundCount = 0;  // entries in openList
bool foundFull = false;
bool portsComplete = false;  // the last port check ran to the end

// --- Part B, step 3: the router's UPnP port forwards (read-only) ------------------
// Asks the router (and only the router) whether it is an Internet Gateway
// Device, reads its description, then asks for port forward 0, 1, 2... until
// it says there are no more (max kMaxForwards). Read-only: net_probe.cpp
// can only send GetGenericPortMappingEntry, never a change.
constexpr size_t kMaxForwards = 32;
constexpr uint32_t kSsdpWaitMs = 1500;
constexpr uint32_t kConnWaitMs = 2000;
constexpr uint32_t kReadWaitMs = 4000;
constexpr size_t kDescMaxBytes = 24 * 1024;  // a description is a few KB
constexpr size_t kBufLen = 1536;              // one SOAP answer / SSDP answer
constexpr size_t kForwardPage = 16;

enum class UStep : uint8_t { Ask, AskGroup, DescOpen, DescRead, EntryOpen, EntryRead };
// What we learned about the router's UPnP.
enum class UState : uint8_t { None, Off, Locked, Listed, Error };

struct Upnp {
  bool wanted = false;
  UStep step = UStep::Ask;
  int fd = -1;
  bool udp = false;
  uint32_t router = 0;
  uint32_t stepAtMs = 0;
  upnp::Url desc;
  upnp::Url control;
  char type[80] = "";
  uint16_t index = 0;
  size_t got = 0;  // bytes of the current answer
  upnp::DescScanner* scan = nullptr;
  char* buf = nullptr;  // kBufLen, only while running
};
Upnp up;
UState upState = UState::None;
upnp::Mapping* forwards = nullptr;  // kMaxForwards, kept until we leave
size_t forwardCount = 0;
bool forwardsFull = false;

const char* upStateName(UState st) {
  switch (st) {
    case UState::None: return "none";
    case UState::Off: return "off";
    case UState::Locked: return "locked";
    case UState::Listed: return "listed";
    case UState::Error: return "error";
  }
  return "none";
}

// The router-level finding: learn.json key + severity.
const char* upKey(UState st) {
  switch (st) {
    case UState::Off: return "chk_upnp_off";
    case UState::Locked: return "chk_upnp_locked";
    case UState::Listed: return "chk_upnp_on";
    case UState::Error: return "chk_upnp_error";
    case UState::None: break;
  }
  return nullptr;
}
chk::Sev upSev(UState st) {
  return (st == UState::Locked || st == UState::Listed) ? chk::kLow : (st == UState::Error ? chk::kInfo : chk::kOk);
}

// Worst of the router finding and every forward.
chk::Sev upnpWorst() {
  chk::Sev w = upSev(upState);
  for (size_t i = 0; forwards && i < forwardCount; ++i) {
    const chk::Sev f = chk::forwardSev(forwards[i].intPort, forwards[i].enabled);
    if (f > w) w = f;
  }
  return w;
}

void upClose() {
  if (up.fd >= 0) {
    if (up.udp) net_probe::udpClose(up.fd);
    else net_probe::tcpClose(up.fd);
  }
  up.fd = -1;
  up.got = 0;
}

void upFree() {
  upClose();
  delete up.scan;
  up.scan = nullptr;
  delete[] up.buf;
  up.buf = nullptr;
}

void freeForwards() {
  delete[] forwards;
  forwards = nullptr;
  forwardCount = 0;
  forwardsFull = false;
}

void ipTextOf(uint32_t ip, char* out, size_t len);
void fillForward(const upnp::Mapping& m, JsonObject o) {
  o["ext"] = m.extPort;
  o["proto"] = m.tcp ? "TCP" : "UDP";
  // ArduinoJson copies a (non-const) char array, so a local is fine.
  char ip[16];
  if (m.client) {
    ipTextOf(m.client, ip, sizeof(ip));
    o["ip"] = ip;
  }
  o["int"] = m.intPort;
  o["enabled"] = m.enabled;
  if (!m.anyRemote) o["limited"] = true;  // open only to one outside address
  // The label comes from whatever app made the forward: clean it like any
  // name from outside before it goes into JSON.
  char d[sizeof(m.desc)];
  safe_text::copy(d, sizeof(d), reinterpret_cast<const uint8_t*>(m.desc), strlen(m.desc));
  o["desc"] = d;
  const chk::Port* p = chk::portInfo(m.intPort);
  if (p) o["service"] = p->service;
  o["key"] = "chk_fwd";
  o["sev"] = chk::sevName(chk::forwardSev(m.intPort, m.enabled));
}

bool running() { return sweep.phase != Phase::Idle; }

const char* phaseName(Phase p) {
  switch (p) {
    case Phase::Idle: return "idle";
    case Phase::Ask: return "ask";
    case Phase::Settle1: return "listen";
    case Phase::AskAgain: return "ask_again";
    case Phase::Settle2: return "listen";
    case Phase::Names: return "names";
    case Phase::Ports: return "ports";
    case Phase::Upnp: return "upnp";
  }
  return "idle";
}

void ipBytes(uint32_t hostOrder, uint8_t out[4]) {
  out[0] = static_cast<uint8_t>(hostOrder >> 24);
  out[1] = static_cast<uint8_t>(hostOrder >> 16);
  out[2] = static_cast<uint8_t>(hostOrder >> 8);
  out[3] = static_cast<uint8_t>(hostOrder);
}

uint32_t hostOrder(const IPAddress& a) {
  return (static_cast<uint32_t>(a[0]) << 24) | (static_cast<uint32_t>(a[1]) << 16) |
         (static_cast<uint32_t>(a[2]) << 8) | a[3];
}

void fillProgress(JsonObject o) {
  o["running"] = running();
  o["phase"] = phaseName(sweep.phase);
  o["sent"] = sweep.sent;
  o["total"] = sweep.total;
  o["found"] = lan_watch::hostTotal();
  o["capped"] = sweep.range.capped;
  if (ports.wanted) {
    o["checked"] = ports.checked;
    o["ports_total"] = ports.total;
    o["open"] = foundCount;
  }
  if (up.wanted) o["forwards"] = forwardCount;
}

void ipText(uint32_t hostOrderIp, char* out, size_t len) {
  snprintf(out, len, "%u.%u.%u.%u", static_cast<unsigned>(hostOrderIp >> 24), static_cast<unsigned>((hostOrderIp >> 16) & 0xff),
           static_cast<unsigned>((hostOrderIp >> 8) & 0xff), static_cast<unsigned>(hostOrderIp & 0xff));
}

void ipTextOf(uint32_t ip, char* out, size_t len) { ipText(ip, out, len); }

void fillOpen(const OpenPort& f, JsonObject o) {
  char ip[16];
  ipText(f.ip, ip, sizeof(ip));
  o["ip"] = ip;
  o["port"] = f.port;
  const chk::Port* p = chk::portInfo(f.port);
  if (p) {
    o["service"] = p->service;
    o["key"] = p->key;
  }
  o["sev"] = chk::sevName(static_cast<chk::Sev>(f.sev));
  if (f.ip == ports.gateway) o["gateway"] = true;
  if (!extras) return;
  const PortExtra& x = extras[&f - openList];
  if (x.text[0]) {
    // Printable ASCII only (probe_parse.h), so valid UTF-8 for JSON.
    char t[sizeof(x.text)];
    strlcpy(t, x.text, sizeof(t));
    o["text"] = t;
    o["text_kind"] = x.kind == kBannerText ? "banner" : (x.kind == kTitleText ? "title" : "server");
  }
  if (const char* k = probe::findingKey(static_cast<probe::Finding>(x.finding))) o["finding"] = k;
}

// Per-device result of the port check: the worst open port decides the
// device's grade (chk::gradeOf), the worst device the overall grade. A
// device with nothing open is an A and isn't listed.
struct DeviceSum {
  uint32_t ip;
  uint8_t worst;  // chk::Sev
  uint8_t open;
};

void macText(const uint8_t* m, char* out, size_t len) {
  snprintf(out, len, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

size_t summarize(DeviceSum* out, size_t max, chk::Sev& overall) {
  size_t n = 0;
  overall = chk::kOk;
  for (size_t i = 0; i < foundCount; ++i) {
    const OpenPort& f = openList[i];
    if (f.sev > overall) overall = static_cast<chk::Sev>(f.sev);
    size_t k = 0;
    while (k < n && out[k].ip != f.ip) ++k;
    if (k == n) {
      if (n >= max) continue;
      out[n++] = DeviceSum{f.ip, f.sev, 0};
    }
    if (f.sev > out[k].worst) out[k].worst = f.sev;
    if (out[k].open < 255) out[k].open++;
  }
  // The router's UPnP findings count towards the overall letter too, and
  // so does a second device claiming the router's address (spoof hint).
  const chk::Sev u = upnpWorst();
  if (u > overall) overall = u;
  uint8_t r[6], o[6];
  uint16_t claims;
  if (lan_watch::spoofHint(r, o, claims) && overall < chk::kMedium) overall = chk::kMedium;
  return n;
}

// Spoof hints from the passive device list (lan_watch, receive-only):
// {spoof: {key, sev, router_mac, other_mac, claims}?, two_ips: {key, sev, count}?}
void fillHints(JsonObject out) {
  uint8_t r[6], o[6];
  uint16_t claims;
  if (lan_watch::spoofHint(r, o, claims)) {
    JsonObject sp = out["spoof"].to<JsonObject>();
    sp["key"] = "chk_spoof";
    sp["sev"] = chk::sevName(chk::kMedium);
    char m[18];
    macText(r, m, sizeof(m));
    sp["router_mac"] = m;
    macText(o, m, sizeof(m));
    sp["other_mac"] = m;
    sp["claims"] = claims;
  }
  if (const size_t two = lan_watch::twoIpCount()) {
    JsonObject t = out["two_ips"].to<JsonObject>();
    t["key"] = "chk_two_ips";
    t["sev"] = chk::sevName(chk::kInfo);
    t["count"] = two;
  }
}

void freeScratch() {
  delete[] scratch;
  scratch = nullptr;
}

void closeSlots() {
  for (Slot& s : ports.slots) {
    if (s.fd >= 0) net_probe::tcpClose(s.fd);
    s = Slot{};
  }
  freeScratch();
}

// A door answered: remember it. Returns its openList index, -1 if full.
int addOpen(const Slot& s) {
  if (foundCount >= kMaxOpen) {
    foundFull = true;
    return -1;
  }
  OpenPort& f = openList[foundCount];
  f.ip = s.ip;
  f.port = s.port;
  f.sev = static_cast<uint8_t>(chk::portSev(s.port, s.ip == ports.gateway));
  if (extras) memset(&extras[foundCount], 0, sizeof(PortExtra));
  return static_cast<int>(foundCount++);
}

// One finished connection: close it, and announce the door if it was open.
void portDone(Slot& s) {
  net_probe::tcpClose(s.fd);
  ++ports.checked;
  if (s.idx >= 0) {
    const OpenPort& f = openList[s.idx];
    bus::emit("checkup.port", [&](JsonObject o) { fillOpen(f, o); });
  }
  s = Slot{};
}

// Turns what an open door said into its text and finding (probe_parse.h).
void readProbe(const Slot& s, const Scratch& sc) {
  if (!extras || s.idx < 0) return;
  PortExtra& x = extras[s.idx];
  OpenPort& f = openList[s.idx];
  probe::Finding fnd = probe::Finding::None;
  if (s.stage == kBanner) {
    if (probe::bannerLine(sc.banner, s.got, x.text, sizeof(x.text))) {
      x.kind = kBannerText;
      if (probe::hasVersion(x.text)) fnd = probe::Finding::Version;
      x.camHint = probe::looksLikeCamera(x.text);
    }
  } else {
    const probe::HttpScanner& h = sc.http;
    fnd = probe::webFinding(h);
    if (h.title()[0]) {
      strlcpy(x.text, h.title(), sizeof(x.text));
      x.kind = kTitleText;
    } else if (h.server()[0]) {
      strlcpy(x.text, h.server(), sizeof(x.text));
      x.kind = kServerText;
    }
    if (fnd == probe::Finding::None && probe::hasVersion(h.server())) {
      fnd = probe::Finding::Version;
      strlcpy(x.text, h.server(), sizeof(x.text));
      x.kind = kServerText;
    }
    x.camHint = probe::looksLikeCamera(h.title()) || probe::looksLikeCamera(h.server());
  }
  x.finding = static_cast<uint8_t>(fnd);
  // A plain page that only sends you on to HTTPS is fine (Info); the other
  // findings can only raise a port's severity.
  if (fnd == probe::Finding::HttpsOnly) f.sev = chk::kInfo;
  else if (probe::findingSev(fnd) > f.sev) f.sev = probe::findingSev(fnd);
}

// Keeps reading an open door. True when it is done (answer complete, enough
// read, closed, or out of time).
bool probeStep(Slot& s, Scratch& sc, uint32_t now) {
  if (s.stage == kBanner) {
    if (s.got < sizeof(sc.banner)) {
      const int n = net_probe::tcpRead(s.fd, reinterpret_cast<char*>(sc.banner) + s.got, sizeof(sc.banner) - s.got);
      if (n > 0) s.got = static_cast<uint16_t>(s.got + n);
      else if (n < 0) return true;  // closed or failed: use what came
    }
    return s.got >= sizeof(sc.banner) || probe::bannerComplete(sc.banner, s.got) ||
           now - s.startedMs >= probe::kBannerWaitMs;
  }
  for (int rounds = 0; rounds < 4; ++rounds) {
    char chunk[256];
    const int n = net_probe::tcpRead(s.fd, chunk, sizeof(chunk));
    if (n < 0) return true;
    if (n == 0) break;
    sc.http.feed(chunk, static_cast<size_t>(n));
    if (sc.http.enough() || sc.http.bytes() >= probe::kPageMaxBytes) return true;
  }
  return now - s.startedMs >= probe::kPageWaitMs;
}

// Camera finding, once the port check has looked at everything: a device
// whose name, maker, banner or page says "camera" and that has its video
// (RTSP, 554) or web page open.
void markCameras() {
  if (!extras) return;
  for (size_t i = 0; i < foundCount; ++i) {
    const OpenPort& f = openList[i];
    const bool video = f.port == 554;
    if (!video && !probe::isWebPort(f.port)) continue;
    bool hint = false;
    bool hasVideo = false;
    for (size_t k = 0; k < foundCount; ++k) {
      if (openList[k].ip != f.ip) continue;
      hint = hint || extras[k].camHint;
      hasVideo = hasVideo || openList[k].port == 554;
    }
    if (!hint) {
      char what[112];
      lan_watch::describe(f.ip, what, sizeof(what));
      hint = probe::looksLikeCamera(what);
    }
    if (!hint) continue;
    // On the video port; on the web page only when there is no video port
    // and nothing more useful (a plain-HTTP login) is already said there.
    PortExtra& x = extras[i];
    if (!video && (hasVideo || x.finding == static_cast<uint8_t>(probe::Finding::AdminHttp))) continue;
    x.finding = static_cast<uint8_t>(probe::Finding::Camera);
    const uint8_t sev = probe::findingSev(probe::Finding::Camera);
    if (openList[i].sev < sev) openList[i].sev = sev;
  }
}

void freeExtras() {
  delete[] extras;
  extras = nullptr;
}

// Copy the device list into the port check's own target list.
void startPorts(uint32_t now) {
  ports.targetCount = static_cast<uint16_t>(lan_watch::copyIps(ports.targets, kMaxTargets));
  // The board itself isn't in lan_watch's table, but make sure.
  size_t n = 0;
  for (size_t i = 0; i < ports.targetCount; ++i) {
    if (ports.targets[i] != sweep.ownIp) ports.targets[n++] = ports.targets[i];
  }
  ports.targetCount = static_cast<uint16_t>(n);
  ports.host = 0;
  ports.port = 0;
  ports.checked = 0;
  ports.total = static_cast<uint16_t>(ports.targetCount * chk::kPortCount);
  ports.gateway = hostOrder(WiFi.gatewayIP());
  // Room to read banners and start pages. Without it (memory short) the
  // check still runs, as plain connect-and-close.
  if (!extras) extras = new (std::nothrow) PortExtra[kMaxOpen];
  freeScratch();
  if (extras) scratch = new (std::nothrow) Scratch[chk::kMaxInFlight];
  if (!scratch) LOGW("chk", "low memory: checking ports without reading what they say");
  sweep.phase = Phase::Ports;
  sweep.nextAtMs = now;
  LOGI("chk", "port check started (ACTIVE): %u devices x %u ports", static_cast<unsigned>(ports.targetCount),
       static_cast<unsigned>(chk::kPortCount));
}

// Ends the UPnP step with what we learned, then the whole check.
void finish(const char* why);
void upnpDone(UState st) {
  upState = st;
  upFree();
  LOGI("chk", "router UPnP: %s, %u forward%s", upStateName(st), static_cast<unsigned>(forwardCount),
       forwardCount == 1 ? "" : "s");
  finish(nullptr);
}

void startUpnp(uint32_t now) {
  upFree();
  freeForwards();
  upState = UState::None;
  up.router = net_probe::router();
  up.buf = new (std::nothrow) char[kBufLen];
  up.scan = new (std::nothrow) upnp::DescScanner();
  forwards = new (std::nothrow) upnp::Mapping[kMaxForwards];
  if (!up.buf || !up.scan || !forwards || up.router == 0) {
    freeForwards();
    upnpDone(UState::Error);
    return;
  }
  up.step = UStep::Ask;
  up.index = 0;
  sweep.phase = Phase::Upnp;
  sweep.nextAtMs = now;
  LOGI("chk", "router check started (ACTIVE, read-only): asking the router about UPnP port forwards");
}

// Reads what has arrived on the TCP answer. True once it is complete (the
// router closed) or the buffer is full; false while still waiting.
// `sink` gets every piece (description scanner), or pieces go into up.buf.
bool upReadAnswer(bool toScanner, bool& failed) {
  failed = false;
  for (int rounds = 0; rounds < 8; ++rounds) {
    char* dst;
    size_t room;
    char chunk[256];
    if (toScanner) {
      dst = chunk;
      room = sizeof(chunk);
    } else {
      if (up.got + 1 >= kBufLen) return true;  // full: parse what we have
      dst = up.buf + up.got;
      room = kBufLen - 1 - up.got;
    }
    const int n = net_probe::tcpRead(up.fd, dst, room);
    if (n == -2) return true;
    if (n < 0) {
      failed = up.got == 0;
      return true;
    }
    if (n == 0) return false;
    if (toScanner) {
      up.scan->feed(chunk, static_cast<size_t>(n));
      up.got += static_cast<size_t>(n);
      if (up.scan->found() || up.got >= kDescMaxBytes) return true;
    } else {
      up.got += static_cast<size_t>(n);
      up.buf[up.got] = '\0';
    }
  }
  return false;
}


// The network joined right now: name + router BSSID. False when not joined.
bool current(char ssid[33], uint8_t bssid[6]) {
  if (!station::joined()) return false;
  // The name the board joined with (typed on the phone); cleaned anyway,
  // like every name that ends up in JSON (safe_text.h).
  const String name = WiFi.SSID();
  safe_text::copy(ssid, 33, reinterpret_cast<const uint8_t*>(name.c_str()), name.length());
  const uint8_t* b = WiFi.BSSID();
  if (!b) return false;
  memcpy(bssid, b, 6);
  return true;
}

int findConsent(const char* ssid, const uint8_t* bssid) {
  for (size_t i = 0; i < consentCount; ++i) {
    if (strcmp(consents[i].ssid, ssid) == 0 && memcmp(consents[i].bssid, bssid, 6) == 0) return static_cast<int>(i);
  }
  return -1;
}


void fillStatus(JsonObject o) {
  o["enabled"] = config::checkupOn();
  char ssid[33];
  uint8_t bssid[6];
  const bool joined = current(ssid, bssid);
  o["joined"] = joined;
  if (joined) {
    char b[18];
    macText(bssid, b, sizeof(b));
    o["ssid"] = ssid;
    o["bssid"] = b;
    o["consent"] = findConsent(ssid, bssid) >= 0;
  } else {
    o["consent"] = false;
  }
  o["consents"] = consentCount;
  o["max_consents"] = kMaxConsents;
  o["demo"] = demo::enabled();
  // Part B: the device sweep is built; the port check comes later.
  o["lan_ready"] = true;
  o["running"] = running();
}

void announce() { bus::emit("checkup.state", fillStatus); }

chk::Sec secOf(wifi_auth_mode_t a) {
  switch (a) {
    case WIFI_AUTH_OPEN: return chk::Sec::Open;
    case WIFI_AUTH_WEP: return chk::Sec::Wep;
    case WIFI_AUTH_WPA_PSK: return chk::Sec::Wpa;
    case WIFI_AUTH_WPA_WPA2_PSK: return chk::Sec::WpaWpa2;
    case WIFI_AUTH_WPA2_PSK: return chk::Sec::Wpa2;
    case WIFI_AUTH_WPA2_ENTERPRISE: return chk::Sec::Enterprise;
    case WIFI_AUTH_WPA3_ENT_192: return chk::Sec::Enterprise;
    case WIFI_AUTH_WPA3_PSK: return chk::Sec::Wpa3;
    case WIFI_AUTH_WPA2_WPA3_PSK: return chk::Sec::Wpa2Wpa3;
    default: return chk::Sec::Unknown;  // WAPI, and OWE on newer cores
  }
}

bool usesTkip(wifi_cipher_type_t c) {
  return c == WIFI_CIPHER_TYPE_TKIP || c == WIFI_CIPHER_TYPE_TKIP_CCMP;
}

// The plain-words value shown next to each row.
void rowValue(const chk::Row& r, const wifi_ap_record_t& ap, const chk::AirInput& in, char* out, size_t len) {
  switch (r.check) {
    case chk::Check::Encryption:
      snprintf(out, len, "%s%s", chk::secName(in.sec), in.tkip ? " with TKIP" : "");
      break;
    case chk::Check::Wps:
      snprintf(out, len, "%s", in.wps ? "on" : "off");
      break;
    case chk::Check::Signal:
      snprintf(out, len, "%d dBm", static_cast<int>(ap.rssi));
      break;
    case chk::Check::Channel:
      if (in.neighbours < 0) snprintf(out, len, "channel %u; scan to compare", ap.primary);
      else snprintf(out, len, "channel %u, %d other network%s on or next to it", ap.primary,
                    static_cast<int>(in.neighbours), in.neighbours == 1 ? "" : "s");
      break;
    case chk::Check::Lookalike:
      snprintf(out, len, "%u alert%s", in.lookalikes, in.lookalikes == 1 ? "" : "s");
      break;
  }
}

const char* airCmd(JsonVariantConst, JsonObject out) {
  if (demo::enabled()) return "demo mode is on: the check-up only looks at a real network you joined";
  char ssid[33];
  uint8_t bssid[6];
  if (!current(ssid, bssid)) return "join your network first (Network tab)";
  // What the board learned from the router while connecting: no frames
  // are sent to get this.
  wifi_ap_record_t ap;
  if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return "couldn't read the connection; try again in a moment";

  chk::AirInput in;
  in.sec = secOf(ap.authmode);
  in.tkip = usesTkip(ap.pairwise_cipher) || usesTkip(ap.group_cipher);
  in.wps = ap.wps;
  in.rssi = ap.rssi;
  in.neighbours = static_cast<int16_t>(wifi_scanner::neighbours(ap.primary, ssid, kScanFreshMs));
  const size_t alerts = monitor::alertsNaming(ssid);
  in.lookalikes = alerts > 255 ? 255 : static_cast<uint8_t>(alerts);

  chk::Row rows[chk::kMaxRows];
  const size_t n = chk::airCheck(in, rows, chk::kMaxRows);

  char b[18];
  macText(bssid, b, sizeof(b));
  out["ssid"] = ssid;
  out["bssid"] = b;
  out["channel"] = ap.primary;
  out["rssi"] = ap.rssi;
  out["security"] = chk::secName(in.sec);
  // Not const: ArduinoJson 7 keeps only a pointer to a const char array
  // (it takes it for a string literal), and this one is gone after return.
  char g[2] = {chk::grade(rows, n), '\0'};
  out["grade"] = g;
  out["worst"] = chk::sevName(chk::worst(rows, n));
  JsonArray a = out["rows"].to<JsonArray>();
  for (size_t i = 0; i < n; ++i) {
    JsonObject r = a.add<JsonObject>();
    r["check"] = chk::checkName(rows[i].check);
    r["sev"] = chk::sevName(rows[i].sev);
    r["key"] = rows[i].key;
    r["title"] = chk::title(rows[i].key);
    char v[64];
    rowValue(rows[i], ap, in, v, sizeof(v));
    r["value"] = v;
  }
  LOGI("chk", "over-the-air check-up: grade %c", g[0]);
  return nullptr;
}

void finish(const char* why) {
  const uint32_t took = (millis() - sweep.startedMs) / 1000;
  const uint16_t sent = sweep.sent;
  const bool capped = sweep.range.capped;
  const bool withPorts = ports.wanted;
  if (withPorts) portsComplete = (why == nullptr);
  const bool withUpnp = up.wanted;
  if (withUpnp && why) upState = UState::None;  // stopped: we don't know
  closeSlots();
  closeNames();
  upFree();
  if (withPorts) markCameras();
  sweep.phase = Phase::Idle;
  const size_t found = lan_watch::hostTotal();
  if (why) LOGI("chk", "device check stopped: %s", why);
  else if (sent == 0 && !withPorts) LOGI("chk", "router check done, %lu s", static_cast<unsigned long>(took));
  else LOGI("chk", "device check done: %u questions, %u devices known, %lu s", sent, static_cast<unsigned>(found),
            static_cast<unsigned long>(took));
  bus::emit("checkup.done", [&](JsonObject d) {
    d["sent"] = sent;
    d["found"] = found;
    d["took_s"] = took;
    d["capped"] = capped;
    if (withPorts) {
      d["checked"] = ports.checked;
      d["ports_total"] = ports.total;
      d["open"] = foundCount;
      if (foundFull) d["open_full"] = true;
      DeviceSum sums[kMaxTargets];
      chk::Sev overall;
      const size_t withOpen = summarize(sums, kMaxTargets, overall);
      // Not const: ArduinoJson 7 keeps only a pointer to a const char array.
      char g[2] = {chk::gradeOf(overall), '\0'};
      d["grade"] = g;
      d["devices_checked"] = ports.targetCount;
      d["devices_open"] = withOpen;
    }
    if (withUpnp && !why) {
      d["upnp"] = upStateName(upState);
      d["forwards"] = forwardCount;
    }
    if (why) d["stopped"] = why;
  });
  announce();
}

// Why the sweep may not run right now, or nullptr if it may.
const char* gateProblem() {
  if (demo::enabled()) return "demo mode is on: the device check only runs on a real network you own";
  if (!config::checkupOn()) return "switch on Network Check-up in Settings first";
  if (!station::joined()) return "join your network first (Network tab)";
  if (!allowedHere()) return "tick \"I own this network\" for this network first";
  return nullptr;
}

const char* startCmd(JsonVariantConst params, JsonObject out) {
  const bool lan = params["lan"] | false;
  const bool wantPorts = params["ports"] | false;
  const bool wantUpnp = params["upnp"] | false;
  if (!lan && !wantPorts && !wantUpnp) return "say {\"lan\": true} to find every device, add \"ports\": true to check their open ports";
  if (const char* why = gateProblem()) return why;
  if (running()) {
    fillProgress(out);
    return nullptr;
  }
  if (!lan_watch::listening()) return "the device list isn't listening yet; try again in a few seconds";
  if (!net_probe::ready()) return "couldn't find the network connection; try again in a moment";
  chk::SweepRange r;
  const uint32_t own = hostOrder(WiFi.localIP());
  if (!chk::sweepRange(own, hostOrder(WiFi.subnetMask()), r)) return "this network has no other addresses to check";
  if (!lan && wantPorts && lan_watch::hostTotal() == 0) return "no devices known yet: run \"Find every device\" first";
  sweep = Sweep{};
  sweep.range = r;
  sweep.ownIp = own;
  sweep.startedMs = millis();
  sweep.nextAtMs = sweep.startedMs;
  sweep.progressAtMs = sweep.startedMs;
  ports.wanted = wantPorts;
  up.wanted = wantUpnp;
  ports.checked = 0;
  ports.total = 0;
  if (wantPorts) {
    // A new port check starts a new results list.
    foundCount = 0;
    foundFull = false;
    portsComplete = false;
  }
  if (lan) {
    sweep.next = r.first;
    sweep.total = static_cast<uint16_t>(r.last - r.first + 1 - ((own >= r.first && own <= r.last) ? 1 : 0));
    sweep.phase = Phase::Ask;
    LOGI("chk", "device check started (ACTIVE): asking %u addresses%s", sweep.total,
         r.capped ? " (big network: only the board's own /24)" : "");
  } else if (wantPorts) {
    startPorts(sweep.startedMs);
  } else {
    startUpnp(sweep.startedMs);
    if (!running()) return "couldn't start the router check (low memory?); try again";
  }
  announce();
  fillProgress(out);
  return nullptr;
}

// The port check's grades: one per device with something open, and the
// overall result (worst device).
const char* summaryCmd(JsonVariantConst, JsonObject out) {
  DeviceSum sums[kMaxTargets];
  chk::Sev overall;
  const size_t n = summarize(sums, kMaxTargets, overall);
  const bool any = portsComplete || foundCount > 0;
  out["checked"] = any ? ports.targetCount : 0;
  out["complete"] = portsComplete;
  out["running"] = running() && ports.wanted;
  if (any) {
    char g[2] = {chk::gradeOf(overall), '\0'};
    out["grade"] = g;
    out["worst"] = chk::sevName(overall);
  }
  fillHints(out);
  JsonArray a = out["devices"].to<JsonArray>();
  for (size_t i = 0; i < n; ++i) {
    JsonObject o = a.add<JsonObject>();
    char ip[16];
    ipText(sums[i].ip, ip, sizeof(ip));
    o["ip"] = ip;
    char g[2] = {chk::gradeOf(static_cast<chk::Sev>(sums[i].worst)), '\0'};
    o["grade"] = g;
    o["worst"] = chk::sevName(static_cast<chk::Sev>(sums[i].worst));
    o["open"] = sums[i].open;
    if (sums[i].ip == ports.gateway) o["gateway"] = true;
  }
  return nullptr;
}

// The router's UPnP result: {state, key?, sev?, total, forwards: [...],
// next?, full?}, 16 forwards per page.
const char* upnpCmd(JsonVariantConst params, JsonObject out) {
  const size_t from = params["from"] | 0;
  out["state"] = upStateName(upState);
  if (const char* k = upKey(upState)) {
    out["key"] = k;
    out["sev"] = chk::sevName(upSev(upState));
  }
  out["running"] = running() && sweep.phase == Phase::Upnp;
  out["total"] = forwardCount;
  if (forwardsFull) out["full"] = true;
  JsonArray a = out["forwards"].to<JsonArray>();
  size_t i = from;
  for (; forwards && i < forwardCount && i < from + kForwardPage; ++i) fillForward(forwards[i], a.add<JsonObject>());
  if (i < forwardCount) out["next"] = i;
  return nullptr;
}

// Open ports found by the last port check, 16 per page.
const char* portsCmd(JsonVariantConst params, JsonObject out) {
  const size_t from = params["from"] | 0;
  out["total"] = foundCount;
  out["running"] = running() && ports.wanted;
  if (foundFull) out["full"] = true;
  JsonArray a = out["ports"].to<JsonArray>();
  size_t i = from;
  for (; i < foundCount && i < from + kPortPage; ++i) fillOpen(openList[i], a.add<JsonObject>());
  if (i < foundCount) out["next"] = i;
  return nullptr;
}

const char* stopCmd(JsonVariantConst, JsonObject out) {
  if (running()) finish("stopped by you");
  fillProgress(out);
  return nullptr;
}

const char* enableCmd(JsonVariantConst params, JsonObject out) {
  if (!params["on"].is<bool>()) return "say {\"on\": true} or {\"on\": false}";
  const bool on = params["on"].as<bool>();
  if (on != config::checkupOn()) {
    config::setCheckupOn(on);
    LOGI("chk", "Network Check-up mode %s", on ? "ON (opt-in)" : "off");
    announce();
  }
  fillStatus(out);
  return nullptr;
}

const char* consentCmd(JsonVariantConst params, JsonObject out) {
  if (!params["ok"].is<bool>()) return "say {\"ok\": true} to give permission, {\"ok\": false} to take it back";
  const bool ok = params["ok"].as<bool>();
  if (demo::enabled()) return "demo mode is on: permissions are only for real networks";
  char ssid[33];
  uint8_t bssid[6];
  if (!current(ssid, bssid)) return "join the network first: permission is saved for the network the board is on";
  const int i = findConsent(ssid, bssid);
  if (ok) {
    if (!config::checkupOn()) return "switch on Network Check-up in Settings first";
    if (i < 0) {
      if (consentCount >= kMaxConsents) return "8 networks already have permission; forget them in Settings first";
      strlcpy(consents[consentCount].ssid, ssid, sizeof(consents[consentCount].ssid));
      memcpy(consents[consentCount].bssid, bssid, 6);
      consentCount++;
      if (!save()) {
        consentCount--;
        return "couldn't save the permission on the board";
      }
      // The network name is the user's own; the log only says it happened.
      LOGI("chk", "permission saved for the joined network");
      announce();
    }
  } else if (i >= 0) {
    for (size_t k = static_cast<size_t>(i); k + 1 < consentCount; ++k) consents[k] = consents[k + 1];
    consentCount--;
    save();
    LOGI("chk", "permission removed for the joined network");
    announce();
  }
  fillStatus(out);
  return nullptr;
}

const char* clearCmd(JsonVariantConst, JsonObject out) {
  consentCount = 0;
  save();
  LOGI("chk", "all check-up permissions forgotten");
  announce();
  fillStatus(out);
  return nullptr;
}

}  // namespace

void begin() {
  prefsOk = prefs.begin(kNamespace, false);
  if (!prefsOk) LOGW("chk", "settings storage unavailable; check-up permissions won't be saved");
  load();
  bus::registerCommand("checkup.status", "Network Check-up: mode, permission for the joined network",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         fillStatus(out);
                         return nullptr;
                       });
  bus::registerCommand("checkup.enable", "Switch Network Check-up mode on/off {on} (off by default)", enableCmd);
  bus::registerCommand("checkup.consent", "Permission to test the joined network {ok} (needs the mode on)", consentCmd);
  bus::registerCommand("checkup.consent.clear", "Forget every saved check-up permission", clearCmd);
  bus::registerCommand("checkup.start",
                       "Find every device {lan: true} and/or check their open ports {ports: true} (ACTIVE: needs the switch + permission)",
                       startCmd);
  bus::registerCommand("checkup.stop", "Stop the device or port check now", stopCmd);
  bus::registerCommand("checkup.ports", "Open ports found by the last port check {from}", portsCmd);
  bus::registerCommand("checkup.upnp", "The router's UPnP port forwards from the last check {from} (read-only)", upnpCmd);
  bus::registerCommand("checkup.summary", "Port check grades: overall + one per device with something open", summaryCmd);
  bus::registerCommand("checkup.air", "Over-the-air report card for the joined network (listen-only)", airCmd);
}

void update() {
  if (!running()) {
    // Port results name addresses on one network: gone once we leave it.
    if ((foundCount || portsComplete || forwards || extras || upState != UState::None) && !station::joined()) {
      foundCount = 0;
      foundFull = false;
      portsComplete = false;
      freeForwards();
      freeExtras();
      upState = UState::None;
    }
    return;
  }
  // The gate again, before every step: the user can switch off, take the
  // permission back, turn on demo mode or leave the network at any time.
  if (const char* why = gateProblem()) {
    finish(why);
    return;
  }
  const uint32_t now = millis();
  if (now - sweep.progressAtMs >= kProgressEveryMs) {
    sweep.progressAtMs = now;
    bus::emit("checkup.progress", fillProgress);
  }
  if (static_cast<int32_t>(now - sweep.nextAtMs) < 0) return;
  switch (sweep.phase) {
    case Phase::Ask:
    case Phase::AskAgain: {
      const bool again = sweep.phase == Phase::AskAgain;
      // Skip the board itself, and on the second pass every address that
      // already answered (or announced itself).
      while (sweep.next <= sweep.range.last) {
        if (sweep.next == sweep.ownIp) {
          ++sweep.next;
          continue;
        }
        if (again) {
          uint8_t b[4];
          ipBytes(sweep.next, b);
          if (lan_watch::knows(b)) {
            ++sweep.next;
            continue;
          }
        }
        break;
      }
      if (sweep.next > sweep.range.last) {
        sweep.phase = again ? Phase::Settle2 : Phase::Settle1;
        sweep.nextAtMs = now + chk::kSweepSettleMs;
        break;
      }
      if (net_probe::arpWhoHas(sweep.next)) {
        ++sweep.next;
        ++sweep.sent;
      }
      // (queue full: the same address is tried on the next step)
      sweep.nextAtMs = now + chk::kSweepGapMs;
      break;
    }
    case Phase::Settle1:
      sweep.phase = Phase::AskAgain;
      sweep.next = sweep.range.first;
      sweep.nextAtMs = now;
      break;
    case Phase::Settle2:
      // Then ask once, by name, so quiet devices introduce themselves.
      sweep.phase = Phase::Names;
      sweep.nextAtMs = now;
      break;
    case Phase::Names: {
      if (!sweep.namesAsked) {
        sweep.namesAsked = true;
        sweep.nameFd[0] = net_probe::namesAsk(true);
        sweep.nameFd[1] = net_probe::namesAsk(false);
        sweep.namesUntilMs = now + kNamesWaitMs;
        LOGI("chk", "asked once by name (mDNS + SSDP): %s", (sweep.nameFd[0] >= 0 || sweep.nameFd[1] >= 0) ? "sent" : "couldn't send");
      }
      // The answers are picked up by lan_watch on their way in; just empty
      // the sockets so they don't hold on to memory.
      for (int fd : sweep.nameFd) {
        char drop[64];
        uint32_t from;
        while (fd >= 0 && net_probe::ssdpRead(fd, drop, sizeof(drop), from) > 0) {
        }
      }
      if (static_cast<int32_t>(now - sweep.namesUntilMs) < 0) {
        sweep.nextAtMs = now + 100;
        break;
      }
      closeNames();
      if (ports.wanted) startPorts(now);
      else if (up.wanted) startUpnp(now);
      else finish(nullptr);
      break;
    }
    case Phase::Ports: {
      // Collect answers and time-outs first.
      bool busy = false;
      for (size_t i = 0; i < chk::kMaxInFlight; ++i) {
        Slot& sl = ports.slots[i];
        if (sl.fd < 0) continue;
        if (sl.stage != kConnecting) {
          // Reading what an open door says (read-only).
          if (probeStep(sl, scratch[i], now)) {
            readProbe(sl, scratch[i]);
            portDone(sl);
          } else {
            busy = true;
          }
          continue;
        }
        const int r = net_probe::tcpPoll(sl.fd);
        if (r == 1) {
          sl.idx = static_cast<int16_t>(addOpen(sl));
          if (sl.idx >= 0 && scratch && probe::talksFirst(sl.port)) {
            // FTP / SSH / Telnet speak first: listen, send nothing.
            sl.stage = kBanner;
            sl.got = 0;
            sl.startedMs = now;
            busy = true;
          } else if (sl.idx >= 0 && scratch && probe::isWebPort(sl.port) && net_probe::pageAsk(sl.fd, sl.ip, sl.port)) {
            // A web page: the one fixed "GET /" for its start page.
            scratch[i].http = probe::HttpScanner();
            sl.stage = kPage;
            sl.startedMs = now;
            busy = true;
          } else {
            portDone(sl);
          }
        } else if (r == 2 || now - sl.startedMs >= chk::kConnectTimeoutMs) {
          sl.idx = -1;
          portDone(sl);
        } else {
          busy = true;
        }
      }
      if (ports.host >= ports.targetCount) {
        if (!busy) {
          if (up.wanted) startUpnp(now);
          else finish(nullptr);
        }
        break;
      }
      // Then one new connection, if a slot is free.
      for (Slot& sl : ports.slots) {
        if (sl.fd >= 0) continue;
        const uint32_t ip = ports.targets[ports.host];
        const uint16_t port = chk::kPorts[ports.port].port;
        const int fd = net_probe::tcpOpen(ip, port);
        if (fd < 0) {
          // No free socket right now: try again on the next step. Off our
          // subnet (the device list changed under us) can't happen for
          // long, but would loop: count it as checked and move on.
          if (net_probe::ready() && !net_probe::onOwnSubnet(ip)) {
            ++ports.checked;
          } else {
            break;
          }
        } else {
          sl.fd = fd;
          sl.ip = ip;
          sl.port = port;
          sl.startedMs = now;
        }
        if (++ports.port >= chk::kPortCount) {
          ports.port = 0;
          ++ports.host;
        }
        break;
      }
      sweep.nextAtMs = now + chk::kSweepGapMs;
      break;
    }
    case Phase::Upnp: {
      switch (up.step) {
        case UStep::Ask:
        case UStep::AskGroup: {
          if (up.fd < 0) {
            up.fd = net_probe::ssdpAsk(up.router, up.step == UStep::AskGroup);
            up.udp = true;
            up.stepAtMs = now;
            if (up.fd < 0) {
              upnpDone(UState::Error);
              break;
            }
          }
          uint32_t from = 0;
          bool located = false;
          int n;
          while (!located && (n = net_probe::ssdpRead(up.fd, up.buf, kBufLen, from)) > 0) {
            // Only the router's own answer, pointing at the router itself.
            located = from == up.router && upnp::ssdpLocation(up.buf, static_cast<size_t>(n), up.desc) &&
                      up.desc.ip == up.router;
          }
          if (located) {
            upClose();
            up.step = UStep::DescOpen;
            up.stepAtMs = now;
          } else if (now - up.stepAtMs >= kSsdpWaitMs) {
            upClose();
            if (up.step == UStep::Ask) up.step = UStep::AskGroup;
            else upnpDone(UState::Off);  // no answer: UPnP looks off
          }
          break;
        }
        case UStep::DescOpen:
        case UStep::EntryOpen: {
          const bool desc = up.step == UStep::DescOpen;
          const upnp::Url& u = desc ? up.desc : up.control;
          if (up.fd < 0) {
            up.fd = net_probe::tcpOpen(u.ip, u.port);
            up.udp = false;
            up.got = 0;
            if (up.fd < 0) {
              // No free socket yet: try on the next step, for a while.
              if (now - up.stepAtMs >= kConnWaitMs) upnpDone(UState::Error);
              break;
            }
            up.stepAtMs = now;
          }
          const int r = net_probe::tcpPoll(up.fd);
          if (r == 1) {
            const bool sent = desc ? net_probe::httpAsk(up.fd, up.router, u.port, u.path, nullptr, 0)
                                   : net_probe::httpAsk(up.fd, up.router, u.port, u.path, up.type, up.index);
            if (!sent) {
              upnpDone(desc ? UState::Locked : (forwardCount ? UState::Listed : UState::Locked));
              break;
            }
            up.stepAtMs = now;
            up.step = desc ? UStep::DescRead : UStep::EntryRead;
          } else if (r == 2 || now - up.stepAtMs >= kConnWaitMs) {
            // Couldn't reach the description: we don't know (busy or slow router).
            // Mid-list: keep what we have.
            upnpDone(desc ? UState::Error : (forwardCount ? UState::Listed : UState::Locked));
          }
          break;
        }
        case UStep::DescRead: {
          bool failed;
          const bool done = upReadAnswer(true, failed) || now - up.stepAtMs >= kReadWaitMs;
          if (!done) break;
          upClose();
          if (!up.scan->found() || !upnp::controlUrl(up.scan->controlUrl(), up.desc, up.control) ||
              up.control.ip != up.router) {
            // Answers UPnP, but there is no port forward list we can read.
            upnpDone(UState::Locked);
            break;
          }
          strlcpy(up.type, up.scan->serviceType(), sizeof(up.type));
          up.step = UStep::EntryOpen;
          up.stepAtMs = now;
          break;
        }
        case UStep::EntryRead: {
          bool failed;
          const bool done = upReadAnswer(false, failed) || now - up.stepAtMs >= kReadWaitMs;
          if (!done) break;
          upClose();
          upnp::Mapping m;
          const upnp::Answer a = failed ? upnp::Answer::Garbled : upnp::parseEntry(up.buf, up.got, m);
          if (a == upnp::Answer::Entry) {
            forwards[forwardCount++] = m;
            bus::emit("checkup.forward", [&](JsonObject o) { fillForward(m, o); });
            if (forwardCount >= kMaxForwards) {
              forwardsFull = true;
              upnpDone(UState::Listed);
              break;
            }
            ++up.index;
            up.step = UStep::EntryOpen;
            up.stepAtMs = now;
          } else if (a == upnp::Answer::End) {
            upnpDone(UState::Listed);
          } else {
            // Refused (or an answer we can't read) on the first question:
            // the router keeps its list to itself. Later: the list ended.
            upnpDone(up.index == 0 ? UState::Locked : UState::Listed);
          }
          break;
        }
      }
      sweep.nextAtMs = now + chk::kSweepGapMs;
      break;
    }
    case Phase::Idle:
      break;
  }
}

bool allowedHere() {
  if (!config::checkupOn() || demo::enabled()) return false;
  char ssid[33];
  uint8_t bssid[6];
  return current(ssid, bssid) && findConsent(ssid, bssid) >= 0;
}

}  // namespace checkup
