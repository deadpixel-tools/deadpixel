// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/net/lan_watch.h"

#include <WiFi.h>
#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <string.h>

#include <new>

#include "core/bus.h"
#include "core/log.h"
#include "core/net/lan_parse.h"
#include "core/recon/normal.h"
#include "core/recon/oui.h"
#include "hal/board.h"

namespace lan_watch {
namespace {

constexpr size_t kMax = board::kMaxLanHosts;
constexpr size_t kPage = 16;
// How long after stop() the ring buffer is freed: the hook may still be
// running in the WiFi task for a moment after it is taken out.
constexpr uint32_t kFreeDelayMs = 1000;
constexpr size_t kPerLoop = 8;  // frames parsed per loop() pass

struct Host {
  bool used;
  uint8_t mac[6];
  uint8_t ip[4];
  char name[33];
  char info[33];
  char vendor[24];
  uint8_t how;          // lan::Kind bits: how we heard it
  bool dhcpServer;      // answered DHCP: the router (or a second DHCP server!)
  bool twoIps;          // answered ARP for two addresses (extender, or spoofing)
  uint8_t ip2[4];       // the other address it answered for
  uint32_t answeredMs;  // its last ARP answer
  uint32_t firstMs, lastMs;
  uint32_t frames;
};

Host* hosts = nullptr;            // allocated while joined, freed after
RingbufHandle_t ring = nullptr;
volatile bool hookOn = false;
struct netif* hooked = nullptr;
netif_input_fn originalInput = nullptr;
uint32_t freeAtMs = 0;           // pending free of ring + hosts (0 = none)
volatile uint32_t framesIn = 0;  // frames copied by the hook
volatile uint32_t dropped = 0;   // ring full
uint32_t parsed = 0;
uint8_t ownMac[6];
// start() was asked for but couldn't get its buffers (memory is short for a
// moment, e.g. while a page loads): update() tries again every few seconds.
bool wanted = false;
uint32_t retryAtMs = 0;
bool warned = false;
constexpr uint32_t kRetryMs = 5000;
// Spoof hint: who claims the router's address (receive-only, lan_parse.h).
lan::GatewayWatch gwWatch;
uint8_t gwIp[4] = {0};
uint8_t gwReported[6] = {0};  // the last other claimant we announced

// Runs in the WiFi driver's task for EVERY frame on the joined network:
// must be quick, never block, never log. Copies the interesting ones,
// then always hands the frame on unchanged.
err_t hookInput(struct pbuf* p, struct netif* n) {
  if (hookOn && ring && p && p->tot_len >= 14) {
    uint8_t head[80];
    const u16_t h = pbuf_copy_partial(p, head, sizeof(head), 0);
    if (lan::interesting(head, h)) {
      const size_t len = p->tot_len < lan::kMaxCopy ? p->tot_len : lan::kMaxCopy;
      void* dst = nullptr;
      if (xRingbufferSendAcquire(ring, &dst, len, 0) == pdTRUE && dst) {
        pbuf_copy_partial(p, dst, static_cast<u16_t>(len), 0);
        xRingbufferSendComplete(ring, dst);
        framesIn = framesIn + 1;
      } else {
        dropped = dropped + 1;
      }
    }
  }
  return originalInput ? originalInput(p, n) : ERR_IF;
}

size_t hostCount() {
  if (!hosts) return 0;
  size_t c = 0;
  for (size_t i = 0; i < kMax; ++i) if (hosts[i].used) ++c;
  return c;
}

void ipText(const uint8_t* ip, char* out, size_t len) {
  snprintf(out, len, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}
void macText(const uint8_t* m, char* out, size_t len) {
  snprintf(out, len, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}
bool ipZero(const uint8_t* ip) { return !(ip[0] | ip[1] | ip[2] | ip[3]); }

void fillHow(uint8_t how, JsonArray a) {
  if (how & lan::kArp) a.add("arp");
  if (how & lan::kDhcp) a.add("dhcp");
  if (how & lan::kMdns) a.add("mdns");
  if (how & lan::kSsdp) a.add("ssdp");
  if (how & lan::kNetbios) a.add("netbios");
  if (how & lan::kAnswered) a.add("answered");
}

void fillHost(const Host& h, JsonObject o) {
  char buf[20];
  macText(h.mac, buf, sizeof(buf));
  o["mac"] = buf;
  if (!ipZero(h.ip)) {
    ipText(h.ip, buf, sizeof(buf));
    o["ip"] = buf;
    const IPAddress gw = WiFi.gatewayIP();
    if (h.ip[0] == gw[0] && h.ip[1] == gw[1] && h.ip[2] == gw[2] && h.ip[3] == gw[3]) o["gateway"] = true;
  }
  if (h.name[0]) o["name"] = h.name;
  if (h.info[0]) o["info"] = h.info;
  if (h.vendor[0]) o["vendor"] = h.vendor;
  else if (oui::isLocallyAdministered(h.mac)) o["rand"] = true;
  if (h.dhcpServer) o["dhcp_server"] = true;
  if (h.twoIps) {
    ipText(h.ip2, buf, sizeof(buf));
    o["also_ip"] = buf;
  }
  fillHow(h.how, o["how"].to<JsonArray>());
  if (normal::lanIsNew(h.mac)) o["new"] = true;  // not on "normal devices"
  o["first"] = h.firstMs;
  o["last"] = h.lastMs;
  o["frames"] = h.frames;
}

Host* find(const uint8_t* mac) {
  for (size_t i = 0; i < kMax; ++i) {
    if (hosts[i].used && memcmp(hosts[i].mac, mac, 6) == 0) return &hosts[i];
  }
  return nullptr;
}

// A free slot, or the one heard least recently.
Host* slot() {
  Host* oldest = &hosts[0];
  for (size_t i = 0; i < kMax; ++i) {
    if (!hosts[i].used) return &hosts[i];
    if ((int32_t)(hosts[i].lastMs - oldest->lastMs) < 0) oldest = &hosts[i];
  }
  return oldest;
}

void record(const lan::Sighting& s) {
  if (memcmp(s.mac, ownMac, 6) == 0) return;
  const uint32_t now = millis();
  Host* h = find(s.mac);
  const bool isNew = !h;
  if (isNew) {
    h = slot();
    memset(h, 0, sizeof(*h));
    h->used = true;
    memcpy(h->mac, s.mac, 6);
    h->firstMs = now;
    oui::lookup(h->mac, h->vendor, sizeof(h->vendor));
  }
  if (s.kind == lan::kArp) {
    // The router's address claimed by a second device? (Checked on every
    // ARP sender, request or answer.)
    const IPAddress g = WiFi.gatewayIP();
    const uint8_t gw[4] = {g[0], g[1], g[2], g[3]};
    if (memcmp(gw, gwIp, 4) != 0) {
      memcpy(gwIp, gw, 4);
      gwWatch.reset(gwIp);
      memset(gwReported, 0, sizeof(gwReported));
    }
    if (gwWatch.see(s.mac, s.ip) && memcmp(gwReported, s.mac, 6) != 0) {
      memcpy(gwReported, s.mac, 6);
      LOGW("lan", "a second device claims the router's address (possible ARP spoofing, or a router/mesh change)");
      bus::emit("lan.spoof", [](JsonObject d) {
        char m[20];
        macText(gwWatch.firstMac(), m, sizeof(m));
        d["router_mac"] = m;
        macText(gwWatch.otherMac(), m, sizeof(m));
        d["other_mac"] = m;
      });
    }
    if (s.arpReply && !isNew && lan::twoAddresses(h->ip, h->answeredMs, s.ip, now)) {
      h->twoIps = true;
      memcpy(h->ip2, h->ip, 4);
    }
    if (s.arpReply) h->answeredMs = now;
  }
  if (!ipZero(s.ip)) memcpy(h->ip, s.ip, 4);
  if (s.name[0]) snprintf(h->name, sizeof(h->name), "%s", s.name);
  if (s.info[0]) snprintf(h->info, sizeof(h->info), "%s", s.info);
  if (s.kind == lan::kDhcp && s.isServer) h->dhcpServer = true;
  h->how |= s.kind;
  if (s.kind == lan::kArp && s.arpReply) h->how |= lan::kAnswered;
  h->lastMs = now;
  h->frames++;
  if (isNew) {
    // What changed: a device not on "normal devices" (alert, once per join).
    normal::onLanDevice(h->mac, h->vendor);
    bus::emit("lan.new", [h](JsonObject d) {
      char buf[20];
      macText(h->mac, buf, sizeof(buf));
      d["mac"] = buf;
      if (!ipZero(h->ip)) {
        ipText(h->ip, buf, sizeof(buf));
        d["ip"] = buf;
      }
      if (h->name[0]) d["name"] = h->name;
      if (h->vendor[0]) d["vendor"] = h->vendor;
      fillHow(h->how, d["how"].to<JsonArray>());
    });
  }
}

void clearTable() {
  if (hosts) memset(hosts, 0, sizeof(Host) * kMax);
}

void unhook() {
  hookOn = false;
  if (hooked && originalInput) hooked->input = originalInput;
  hooked = nullptr;
}

const char* listCmd(JsonVariantConst params, JsonObject out) {
  const uint32_t since = params["since"] | 0u;
  const size_t from = params["from"] | 0u;
  out["now"] = millis();
  out["listening"] = static_cast<bool>(hookOn);
  out["max"] = kMax;
  JsonArray a = out["hosts"].to<JsonArray>();
  if (!hosts) return nullptr;
  size_t added = 0;
  for (size_t i = from; i < kMax; ++i) {
    if (!hosts[i].used) continue;
    if (since != 0 && hosts[i].lastMs <= since) continue;
    if (added == kPage) {
      out["next"] = i;
      break;
    }
    fillHost(hosts[i], a.add<JsonObject>());
    added++;
  }
  return nullptr;
}

}  // namespace

void begin() {
  bus::registerCommand("lan.list", "Devices heard on the joined network {since=0, from=0} (16 per page)", listCmd);
  bus::registerCommand("lan.clear", "Forget the devices heard on the joined network", [](JsonVariantConst, JsonObject out) -> const char* {
    clearTable();
    fillCounts(out);
    return nullptr;
  });
}

void start() {
  wanted = true;
  if (hookOn) return;
  freeAtMs = 0;  // a pending free is cancelled: we reuse the buffers
  if (!ring) ring = xRingbufferCreate(board::kLanQueueBytes, RINGBUF_TYPE_NOSPLIT);
  if (!hosts) hosts = new (std::nothrow) Host[kMax];
  if (!ring || !hosts) {
    if (!warned) LOGW("lan", "short of memory to watch the network; trying again every few seconds");
    warned = true;
    retryAtMs = millis() + kRetryMs;
    return;
  }
  if (warned) LOGI("lan", "memory free again");
  warned = false;
  clearTable();
  memset(gwIp, 0, sizeof(gwIp));
  gwWatch.reset(gwIp);
  memset(gwReported, 0, sizeof(gwReported));
  framesIn = dropped = 0;
  parsed = 0;
  WiFi.macAddress(ownMac);
  esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  struct netif* n = sta ? static_cast<struct netif*>(esp_netif_get_netif_impl(sta)) : nullptr;
  if (!n) {
    LOGW("lan", "station interface not found; device list unavailable");
    return;
  }
  // Already hooked by us (rejoin)? Keep the real original.
  if (n->input != hookInput) originalInput = n->input;
  hooked = n;
  hookOn = true;
  n->input = hookInput;
  LOGI("lan", "listening to network announcements (receive-only)");
}

void stop() {
  wanted = false;
  if (!hookOn && !hosts && !ring) return;
  unhook();
  clearTable();
  freeAtMs = millis() + kFreeDelayMs;
  if (!freeAtMs) freeAtMs = 1;
}

void update() {
  if (freeAtMs && (int32_t)(millis() - freeAtMs) >= 0) {
    freeAtMs = 0;
    if (ring) {
      vRingbufferDelete(ring);
      ring = nullptr;
    }
    delete[] hosts;
    hosts = nullptr;
    return;
  }
  if (wanted && !hookOn && (int32_t)(millis() - retryAtMs) >= 0) start();
  if (!hookOn || !ring || !hosts) return;
  for (size_t k = 0; k < kPerLoop; ++k) {
    size_t len = 0;
    void* item = xRingbufferReceive(ring, &len, 0);
    if (!item) break;
    lan::Sighting s;
    if (lan::parseFrame(static_cast<const uint8_t*>(item), len, s)) record(s);
    vRingbufferReturnItem(ring, item);
    parsed++;
  }
}

size_t hostTotal() { return hostCount(); }

bool listening() { return hookOn; }

bool knows(const uint8_t ip[4]) {
  if (!hosts) return false;
  for (size_t i = 0; i < kMax; ++i) {
    if (hosts[i].used && memcmp(hosts[i].ip, ip, 4) == 0) return true;
  }
  return false;
}

size_t copyIps(uint32_t* out, size_t max) {
  if (!hosts || !out) return 0;
  size_t n = 0;
  for (size_t i = 0; i < kMax && n < max; ++i) {
    const Host& h = hosts[i];
    if (!h.used || ipZero(h.ip)) continue;
    const uint32_t ip = (static_cast<uint32_t>(h.ip[0]) << 24) | (static_cast<uint32_t>(h.ip[1]) << 16) |
                        (static_cast<uint32_t>(h.ip[2]) << 8) | h.ip[3];
    bool dup = false;  // one device can show up under two MACs (e.g. a mesh)
    for (size_t k = 0; k < n; ++k) dup = dup || out[k] == ip;
    if (!dup) out[n++] = ip;
  }
  return n;
}

size_t copyMacs(uint8_t (*out)[6], size_t max) {
  if (!hosts || !out) return 0;
  size_t n = 0;
  for (size_t i = 0; i < kMax && n < max; ++i) {
    if (hosts[i].used) memcpy(out[n++], hosts[i].mac, 6);
  }
  return n;
}

size_t countNew() {
  if (!hosts) return 0;
  size_t n = 0;
  for (size_t i = 0; i < kMax; ++i) {
    if (hosts[i].used && normal::lanIsNew(hosts[i].mac)) n++;
  }
  return n;
}

size_t describe(uint32_t ip, char* out, size_t len) {
  if (!out || len == 0) return 0;
  out[0] = '\0';
  if (!hosts) return 0;
  const uint8_t want[4] = {static_cast<uint8_t>(ip >> 24), static_cast<uint8_t>(ip >> 16),
                           static_cast<uint8_t>(ip >> 8), static_cast<uint8_t>(ip)};
  size_t at = 0;
  for (size_t i = 0; i < kMax; ++i) {
    const Host& h = hosts[i];
    if (!h.used || memcmp(h.ip, want, 4) != 0) continue;
    const int n = snprintf(out + at, len - at, "%s%s %s %s", at ? " " : "", h.name, h.info, h.vendor);
    if (n < 0) break;
    at += static_cast<size_t>(n);
    if (at >= len) {
      at = len - 1;
      break;
    }
  }
  return at;
}

bool spoofHint(uint8_t routerMac[6], uint8_t otherMac[6], uint16_t& claims) {
  if (!gwWatch.changed()) return false;
  memcpy(routerMac, gwWatch.firstMac(), 6);
  memcpy(otherMac, gwWatch.otherMac(), 6);
  claims = gwWatch.otherClaims();
  return true;
}

size_t twoIpCount() {
  if (!hosts) return 0;
  size_t n = 0;
  for (size_t i = 0; i < kMax; ++i) n += hosts[i].used && hosts[i].twoIps;
  return n;
}

void fillCounts(JsonObject o) {
  o["hosts"] = hostCount();
  o["frames"] = static_cast<uint32_t>(framesIn);
  o["dropped"] = static_cast<uint32_t>(dropped);
  o["listening"] = static_cast<bool>(hookOn);
}

}  // namespace lan_watch
