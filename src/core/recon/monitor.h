// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// monitor.h: defensive detectors and monitor mode (Stage 5).
//
// The detectors watch what the sniffer hears for signs of an attack on the
// WiFi around you. They only listen: nothing here transmits, and nothing
// fights back. When one fires, an alert goes to every connected phone and the
// status LED switches to its "alert" double flash.
//
// Detectors (they run whenever the sniffer is listening):
//   deauth_flood   lots of deauthentication / disassociation frames for one
//                  network in a few seconds: someone forcing devices off.
//                  Also caught when the target is DeadPixel's own hotspot.
//   evil_twin      an open (or WEP) network using the same name as a
//                  protected one nearby: a classic fake-network lure.
//   rogue_ap       a radio using the name of a network you trusted, that is
//                  not one of the radios you trusted (see trusted.h).
//   hotspot_clone  someone broadcasting DeadPixel's own hotspot name.
//   karma          one access point answering probe requests under several
//                  different network names: it pretends to be whatever
//                  network your phone asks for.
//   tracker        (Stage 6, from the BLE scanner) a Bluetooth tracker that
//                  is away from its owner and has stayed near DeadPixel for
//                  10 minutes. See ble_scanner.h.
//   security_down, security_up, wps_on, radio_changed
//                  "What changed": a trusted radio no longer looks like it
//                  did when you trusted it (weaker or stronger security, WPS
//                  switched on, new channel or country). See trusted.h and
//                  docs/what-changed.md. "That's fine" = norm.accept.
//   new_lan_device a device not on "normal devices" joined your network
//                  (info; see normal.h). "Mine" = norm.accept {mac}.
//
// Monitor mode keeps the listener running for the detectors: if anything
// stops it (a WiFi scan, Hunt mode ending), it comes back by itself. It can
// also start on power-up, so the board can sit out of sight with no phone
// connected and still collect alerts (kept in RAM until reboot).
//
// Commands:
//   monitor.start    {"boot": true?}  arm monitor mode (and start listening)
//   monitor.stop                      disarm (and stop listening, if it started it)
//   monitor.boot     {"on": bool}     start monitor mode on power-up
//   monitor.status   -> {armed, boot, listening, unread, total, ...}
//   monitor.alerts   -> {now, alerts: [...newest first]}
//   monitor.ack      mark every alert read (the LED calms down)
//   monitor.dismiss  {"id": n}  hide one alert (it stays quiet while that
//                    attack carries on, and returns after 2 quiet minutes)
//   monitor.clear    hide all alerts, the same way
//   monitor.trace    {"on": bool}  serial-port diagnostics (see monitor.cpp)
// Events:
//   monitor.alert    one alert (new, or "update": true with fresh counts)
//   monitor.state    same fields as monitor.status

#pragma once

#include <functional>

#include "core/history/hist_rec.h"
#include "hal/status_led.h"

namespace monitor {

void begin(StatusLed& led);
void update();  // call from loop()

// Forgets every alert and the detectors' running counts (demo mode
// switching on or off: real and made-up alerts must never mix).
void clearAll();

// Monitor mode is on: the listener should keep running.
bool armed();

// Raised (and kept fresh) by the BLE scanner; see ble_scanner.h.
void trackerAlert(const uint8_t addr[6], const char* label, int8_t rssi, uint32_t minutes);

// What changed, step 3 (normal.h): a device that isn't on "normal devices"
// showed up on the joined network.
void newLanDevice(const uint8_t mac[6], const char* ssid, const char* note);

// For telemetry: unread alerts, and the newest alert's id (0 = none), so a
// phone that missed an alert event notices within two seconds.
size_t unreadCount();

// Network Check-up: alerts (evil twin, rogue AP, karma) that name this
// network, including dismissed ones still in the list.
size_t alertsNaming(const char* ssid);

// For the CYD screen: alerts as the phone's list shows them (dismissed ones
// left out). Pointers point into the alert list: use them straight away.
struct AlertView {
  uint16_t id;
  const char* kind;   // machine name, e.g. "deauth_flood"
  const char* title;  // e.g. "Deauth flood"
  uint8_t sev;        // 1 info, 2 warn, 3 high
  bool read;
  const char* ssid;   // "" if none
  uint8_t ch;         // 0 if unknown
  uint32_t first, last, count;
  const char* note;   // one line of detail, "" if none
};
size_t shownCount();
// The i-th shown alert, newest first (by when it started).
bool shownAt(size_t i, AlertView& out);
bool findAlert(uint16_t id, AlertView& out);
uint16_t newestId();

// Stage 8 history: calls fn(record, slot) for every alert kept (dismissed
// ones too). Rec::extra = the kind number, see kindNameOf().
void histCollect(const std::function<void(hist::Rec&, uint16_t& slot)>& fn);

// Machine name of a kind number from a history record ("" if unknown).
const char* kindNameOf(uint8_t kind);

}  // namespace monitor
