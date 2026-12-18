// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/net/station.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <string.h>

#include "core/bus.h"
#include "core/log.h"
#include "core/net/lan_watch.h"
#include "core/radio.h"
#include "core/recon/demo.h"
#include "hal/board.h"
#include "transport/wifi_ap.h"

namespace station {
namespace {

// How long one attempt to join may take before we give up on it. Joining
// = find the network, associate, WPA handshake, DHCP: usually 2-6 s.
constexpr uint32_t kJoinTimeoutMs = 20000;
// After the link drops, try again after 5, 10, 20, 40, 60, 60... s. While
// the board looks for the network it hops channels, which is hard on the
// hotspot, so it backs off instead of retrying flat out.
constexpr uint32_t kRetryFirstMs = 5000;
constexpr uint32_t kRetryMaxMs = 60000;
// Joining with the saved channel + BSSID skips the all-channel search; if
// that fails twice in a row, search again (the router may have moved).
constexpr uint8_t kFastTriesBeforeSearch = 2;

enum class State : uint8_t { Off, Joining, Joined, Failed };

const char* stateName(State s) {
  switch (s) {
    case State::Off: return "off";
    case State::Joining: return "joining";
    case State::Joined: return "joined";
    case State::Failed: return "failed";
  }
  return "off";
}

Preferences prefs;
constexpr const char* kNamespace = "dp_net";  // its own namespace: Forget = clear it

State state = State::Off;
char ssid[33] = "";
// The password lives here while joined (needed to rejoin after a drop) and
// is wiped with memset on leave. It is never logged or sent anywhere.
char pass[65] = "";
uint8_t bssid[6] = {0};
bool haveBssid = false;
uint8_t channel = 0;
uint32_t sinceMs = 0;        // joined (or started joining) at
uint32_t attemptStartMs = 0;
uint32_t retryAtMs = 0;      // 0 = not waiting to retry
uint8_t attempt = 0;         // attempts since the last success
uint8_t fastFails = 0;
bool everJoined = false;     // this join has worked once: a drop means retry, not fail
bool saveOnJoin = false;     // net.join asked to remember the network
bool autoOnJoin = true;
char error[80] = "";
// Joining with the SAVED password (rejoin, power-up, net.join with no
// pass): the board only connects to the router it was saved with (NVS key
// "bssid"), never to a BSSID or channel the caller names. Otherwise anyone
// on the hotspot could point the saved password at a look-alike router and
// record the handshake (review REVIEW001 #2/#3). A save from before this
// rule has no "bssid" yet: the first good join records it.
bool usingSaved = false;
bool pinned = false;
uint8_t pinBssid[6] = {0};

// Set from the WiFi event task, read in update().
volatile bool evGotIp = false;
volatile bool evDisconnected = false;
volatile uint8_t evReason = 0;

void wipePass() {
  // volatile so the compiler can't drop the wipe as a "dead store".
  volatile char* p = pass;
  for (size_t i = 0; i < sizeof(pass); ++i) p[i] = 0;
}

bool savedExists() { return prefs.isKey("ssid"); }
bool autoJoin() { return prefs.getBool("auto", true); }

// The saved router's BSSID, if one was recorded.
void loadPin() {
  pinned = prefs.getBytesLength("bssid") == sizeof(pinBssid) &&
           prefs.getBytes("bssid", pinBssid, sizeof(pinBssid)) == sizeof(pinBssid);
}

String ipText(const IPAddress& a) { return a.toString(); }

// Plain-English reason for an ESP-IDF disconnect code.
const char* reasonText(uint8_t r) {
  switch (r) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
      return "wrong password?";
    case WIFI_REASON_NO_AP_FOUND:
      return "network not found (out of range, or 5 GHz only?)";
    case WIFI_REASON_ASSOC_FAIL:
    case WIFI_REASON_ASSOC_TOOMANY:
      return "the router turned the board away (full, or MAC filtering?)";
    case WIFI_REASON_BEACON_TIMEOUT:
      return "lost the router's signal";
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_ASSOC_EXPIRE:
      return "the router stopped answering";
    default:
      return "the link dropped";
  }
}

bool wrongPassword(uint8_t r) {
  return r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
         r == WIFI_REASON_HANDSHAKE_TIMEOUT || r == WIFI_REASON_MIC_FAILURE;
}

void fillStatus(JsonObject o) {
  o["state"] = stateName(state);
  o["ssid"] = ssid;
  if (state == State::Joined) {
    o["bssid"] = WiFi.BSSIDstr();
    o["channel"] = WiFi.channel();
    o["rssi"] = WiFi.RSSI();
    o["ip"] = ipText(WiFi.localIP());
    o["gateway"] = ipText(WiFi.gatewayIP());
    o["netmask"] = ipText(WiFi.subnetMask());
    o["dns"] = ipText(WiFi.dnsIP());
  }
  o["since_s"] = state == State::Off ? 0 : (millis() - sinceMs) / 1000;
  o["attempt"] = attempt;
  o["retry_s"] = retryAtMs ? ((int32_t)(retryAtMs - millis()) > 0 ? (retryAtMs - millis()) / 1000 : 0) : 0;
  o["error"] = error;
  if (savedExists()) {
    JsonObject s = o["saved"].to<JsonObject>();
    s["ssid"] = prefs.getString("ssid", "");
    s["auto"] = autoJoin();
  } else {
    o["saved"] = nullptr;
  }
  o["home"] = radio::homeChannel();
  o["hotspot_clients"] = wifi_ap::stationCount();
  lan_watch::fillCounts(o["lan"].to<JsonObject>());
}

void emitState() { bus::emit("net.state", fillStatus); }

void setState(State s) {
  if (s == state) return;
  state = s;
  // Off the network again: deadpixel.local can come back (see wifi_ap.h).
  if (s == State::Off || s == State::Failed) wifi_ap::setMdns(true);
  emitState();
}

// Starts one attempt with whatever is in ssid/pass/bssid/channel.
void beginAttempt() {
  // mDNS would announce the board on the network it joins: off first.
  wifi_ap::setMdns(false);
  evGotIp = false;
  evDisconnected = false;
  attemptStartMs = millis();
  retryAtMs = 0;
  ++attempt;
  const bool fast = haveBssid && channel && fastFails < kFastTriesBeforeSearch;
  // Saved password: always the saved router (all channels if need be).
  const uint8_t* target = usingSaved && pinned ? pinBssid : (fast ? bssid : nullptr);
  WiFi.begin(ssid, pass[0] ? pass : nullptr, fast ? channel : 0, target, true);
}

void stopLink() {
  WiFi.disconnect(false, false);  // keep the station interface on: scans need it
  lan_watch::stop();
}

void giveUp(const char* why) {
  snprintf(error, sizeof(error), "%s", why);
  LOGW("net", "could not join '%s': %s", ssid, why);
  stopLink();
  wipePass();
  retryAtMs = 0;
  setState(State::Failed);
}

// Does the joined network use the hotspot's addresses (192.168.4.x)? Then
// the board couldn't tell the two apart, and replies to the phone could go
// out the wrong way.
bool clashesWithHotspot() {
  const uint32_t mask = static_cast<uint32_t>(WiFi.subnetMask());
  const uint32_t ap = static_cast<uint32_t>(wifi_ap::ip());
  const uint32_t me = static_cast<uint32_t>(WiFi.localIP());
  return (me & mask) == (ap & mask);
}

void onJoined() {
  if (clashesWithHotspot()) {
    giveUp("this network uses 192.168.4.x, the same addresses as DeadPixel's own hotspot");
    return;
  }
  memcpy(bssid, WiFi.BSSID(), 6);
  haveBssid = true;
  // A save from before the router was recorded: pin it now.
  if (usingSaved && !pinned && savedExists()) {
    memcpy(pinBssid, bssid, sizeof(pinBssid));
    pinned = prefs.putBytes("bssid", pinBssid, sizeof(pinBssid)) == sizeof(pinBssid);
  }
  channel = WiFi.channel();
  attempt = 0;
  fastFails = 0;
  everJoined = true;
  error[0] = '\0';
  sinceMs = millis();
  LOGI("net", "joined '%s' on channel %u, address %s", ssid, channel, WiFi.localIP().toString().c_str());
  if (saveOnJoin) {
    saveOnJoin = false;
    prefs.putString("ssid", ssid);
    prefs.putString("pw", pass);
    prefs.putBool("auto", autoOnJoin);
    prefs.putBytes("bssid", bssid, sizeof(bssid));  // the router it worked with
    LOGI("net", "saved '%s' on the board (password not shown)", ssid);
  }
  lan_watch::start();
  setState(State::Joined);
}

void scheduleRetry(const char* why) {
  snprintf(error, sizeof(error), "%s", why);
  uint32_t wait = kRetryFirstMs;
  for (uint8_t i = 1; i < attempt && wait < kRetryMaxMs; ++i) wait *= 2;
  if (wait > kRetryMaxMs) wait = kRetryMaxMs;
  retryAtMs = millis() + wait;
  WiFi.disconnect(false, false);
  LOGI("net", "'%s': %s; trying again in %u s", ssid, why, static_cast<unsigned>(wait / 1000));
  setState(State::Joining);
  emitState();  // retry_s changed
}

const char* joinCmd(JsonVariantConst params, JsonObject out) {
  if (!board::kHasStation) return "this board can't join networks";
  if (demo::enabled()) return "turn demo mode off first: demo mode never touches real networks";
  const char* s = params["ssid"] | "";
  const size_t sLen = strlen(s);
  if (sLen == 0 || sLen > 32) return "network name must be 1 to 32 characters";
  const char* p = params["pass"] | "";
  bool useSaved = false;
  if (!params["pass"].is<const char*>() && savedExists() && prefs.getString("ssid", "") == s) useSaved = true;
  const size_t pLen = strlen(p);
  if (!useSaved && pLen != 0 && (pLen < 8 || pLen > 64)) return "WiFi passwords are 8 to 63 characters";
  if (const char* why = radio::request(radio::User::Station)) return why;
  const char* paused = radio::makeRoom(radio::User::Station);

  if (state != State::Off) stopLink();
  snprintf(ssid, sizeof(ssid), "%s", s);
  wipePass();
  if (useSaved) {
    prefs.getString("pw", pass, sizeof(pass));
  } else {
    snprintf(pass, sizeof(pass), "%s", p);
  }
  haveBssid = false;
  channel = 0;
  usingSaved = useSaved;
  if (useSaved) loadPin();
  const char* b = params["bssid"] | "";
  unsigned m[6];
  // A caller's BSSID/channel only goes with a freshly typed password.
  if (!useSaved && sscanf(b, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
    for (int i = 0; i < 6; ++i) bssid[i] = static_cast<uint8_t>(m[i]);
    channel = params["channel"] | 0;
    haveBssid = channel >= 1 && channel <= 13;
  }
  // Saved only once joining works (onJoined), so a typo never ends up in
  // flash and a power-up never retries a password that can't work.
  saveOnJoin = params["save"] | true;
  autoOnJoin = params["auto"] | true;
  attempt = 0;
  fastFails = 0;
  everJoined = false;
  error[0] = '\0';
  sinceMs = millis();
  // The password itself is never logged.
  LOGI("net", "joining '%s'%s", ssid,
       usingSaved ? (pinned ? " (saved router)" : " (saved, router not recorded yet)")
                  : haveBssid ? " (channel known)" : "");
  beginAttempt();
  setState(State::Joining);
  fillStatus(out);
  if (paused) out["paused"] = paused;
  return nullptr;
}

}  // namespace

bool active() { return state == State::Joining || state == State::Joined; }
bool joined() { return state == State::Joined; }

void leave(const char* why) {
  if (state == State::Off) return;
  const bool was = active();
  stopLink();
  wipePass();
  retryAtMs = 0;
  attempt = 0;
  error[0] = '\0';
  if (was) LOGI("net", "left '%s' (%s)", ssid, why);
  setState(State::Off);
}

void begin() {
  prefs.begin(kNamespace, false);
  // We decide when to rejoin (with back-off), not the driver.
  WiFi.setAutoReconnect(false);
  WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t) { evGotIp = true; },
               ARDUINO_EVENT_WIFI_STA_GOT_IP);
  WiFi.onEvent(
      [](arduino_event_id_t, arduino_event_info_t info) {
        evReason = info.wifi_sta_disconnected.reason;
        evDisconnected = true;
      },
      ARDUINO_EVENT_WIFI_STA_DISCONNECTED);

  bus::registerCommand("net.status", "Joined network: state, address, saved network", [](JsonVariantConst, JsonObject out) -> const char* {
    fillStatus(out);
    return nullptr;
  });
  bus::registerCommand("net.join", "Join a WiFi network {ssid, pass?, bssid?, channel?, save=true, auto=true}", joinCmd);
  bus::registerCommand("net.leave", "Leave the joined network (keeps it saved)", [](JsonVariantConst, JsonObject out) -> const char* {
    leave("you pressed Leave");
    fillStatus(out);
    return nullptr;
  });
  bus::registerCommand("net.forget", "Leave and erase the saved network and password", [](JsonVariantConst, JsonObject out) -> const char* {
    leave("forgotten");
    prefs.clear();
    LOGI("net", "saved network erased");
    fillStatus(out);
    emitState();
    return nullptr;
  });
  bus::registerCommand("net.auto", "Rejoin the saved network at power-up {on}", [](JsonVariantConst params, JsonObject out) -> const char* {
    if (!savedExists()) return "no saved network";
    prefs.putBool("auto", params["on"] | true);
    fillStatus(out);
    emitState();
    return nullptr;
  });

  // Rejoin at power-up if the user asked for it (not in demo mode, which
  // never touches real networks).
  if (savedExists() && autoJoin() && !demo::enabled() && board::kHasStation) {
    prefs.getString("ssid", ssid, sizeof(ssid));
    prefs.getString("pw", pass, sizeof(pass));
    usingSaved = true;
    loadPin();
    sinceMs = millis();
    // It worked before: if the router is off right now, keep retrying
    // (with back-off) instead of giving up after three tries.
    everJoined = true;
    LOGI("net", "rejoining saved network '%s'", ssid);
    beginAttempt();
    state = State::Joining;
  }
}

void update() {
  lan_watch::update();  // also frees its buffers after leaving
  if (state == State::Off || state == State::Failed) {
    evGotIp = evDisconnected = false;
    return;
  }
  const uint32_t now = millis();

  if (evGotIp) {
    evGotIp = false;
    if (state == State::Joining) onJoined();
  }

  if (evDisconnected) {
    evDisconnected = false;
    const uint8_t r = evReason;
    // Our own WiFi.disconnect() (switching networks, backing off) reports
    // "leaving"; that is not a failure of the new attempt.
    if (r == WIFI_REASON_ASSOC_LEAVE && state == State::Joining) return;
    if (state == State::Joined) {
      LOGW("net", "lost '%s': %s", ssid, reasonText(r));
      lan_watch::stop();
      scheduleRetry(reasonText(r));
      return;
    }
    if (state == State::Joining && !retryAtMs) {
      if (haveBssid && channel) ++fastFails;
      // A wrong password on the very first try is the user's typo: say so
      // and stop. After it has worked once, keep trying (routers reboot).
      if (!everJoined && wrongPassword(r)) { giveUp(reasonText(r)); return; }
      if (!everJoined && attempt >= 3) { giveUp(reasonText(r)); return; }
      scheduleRetry(reasonText(r));
      return;
    }
  }

  if (state == State::Joining) {
    if (retryAtMs) {
      if ((int32_t)(now - retryAtMs) >= 0) beginAttempt();
      return;
    }
    if (now - attemptStartMs > kJoinTimeoutMs) {
      if (haveBssid && channel) ++fastFails;
      if (!everJoined) {
        giveUp("timed out (weak signal, or the router didn't hand out an address)");
      } else {
        scheduleRetry("timed out");
      }
    }
  }
}

void view(View& out) {
  out.state = stateName(state);
  snprintf(out.ssid, sizeof(out.ssid), "%s", ssid);
  out.error = error;
  const bool on = state == State::Joined;
  out.rssi = on ? WiFi.RSSI() : 0;
  out.channel = on ? WiFi.channel() : 0;
  out.ip = on ? static_cast<uint32_t>(WiFi.localIP()) : 0;
  out.sinceS = state == State::Off ? 0 : (millis() - sinceMs) / 1000;
  out.attempt = attempt;
  out.retryS = retryAtMs && static_cast<int32_t>(retryAtMs - millis()) > 0 ? (retryAtMs - millis()) / 1000 : 0;
  out.saved = savedExists();
  out.savedSsid[0] = 0;
  if (out.saved) prefs.getString("ssid", out.savedSsid, sizeof(out.savedSsid));
  out.autoJoin = autoJoin();
}

}  // namespace station
