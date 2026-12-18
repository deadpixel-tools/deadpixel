// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// Stage 5: the defensive detectors, alerts and monitor mode (monitor.*),
// with the real device table (devices.*) and trusted list (trusted.*) behind
// them. Host-side only:  pio test -e native
//
// Every test feeds made-up 802.11 frames to the same code the board runs and
// moves a fake clock, so time windows (1 s bursts, 15 s windows, 60 s karma,
// 2-minute "quiet" rule) are tested to the millisecond. Thresholds checked
// here are the ones recorded in CLAUDE.md "Decisions" (2026-12-03).

#include <unity.h>

// The code under test, compiled straight into this test program.
#include "core/recon/devices.cpp"
#include "core/recon/fingerprint.cpp"
#include "core/recon/monitor.cpp"
#include "core/recon/normal.cpp"
#include "core/trusted.cpp"
// Fakes for everything that needs hardware.
#include "fakes.cpp"
#include "fake_net.h"
#include "frames.h"

using frames::Builder;
using frames::mac;

namespace {

StatusLed led;
Builder fb;

const frames::Mac kNetA = mac(0x00, 0x11, 0x22, 0x01);  // a "real" maker prefix
const frames::Mac kNetB = mac(0x02, 0xaa, 0xbb, 0x02);  // random address
const frames::Mac kPhone = mac(0x02, 0xcc, 0xdd, 0x09);

JsonDocument alerts() { return fake::call("monitor.alerts").out; }
size_t alertCount() { return alerts()["alerts"].size(); }
size_t alertCount(const char* kind) {
  size_t n = 0;
  JsonDocument d = alerts();
  for (JsonObject a : d["alerts"].as<JsonArray>()) if (strcmp(a["kind"] | "", kind) == 0) n++;
  return n;
}
JsonObject firstAlert(JsonDocument& d) { return d["alerts"][0].as<JsonObject>(); }

void feed(const sniffer::Frame& f) { fake::feed(f); }

// n deauths for `net`, `stepMs` apart, starting now.
void deauths(const uint8_t* net, int n, uint32_t stepMs, uint8_t subtype = sniffer::kDeauth,
             const uint8_t* target = frames::kBroadcast) {
  for (int i = 0; i < n; ++i) {
    if (i) fake::advance(stepMs);
    feed(frames::deauth(fb, net, target, subtype));
  }
}

// Lets monitor::update() run its 2-second device-table check.
void runCheck() {
  fake::advance(2001);
  monitor::update();
}

std::string macText(const uint8_t* m) {
  char s[18];
  frames::macStr(m, s);
  return s;
}

}  // namespace

void setUp() {
  fake::advance(10 * 60 * 1000);  // each test starts long after the last one
  fake::clearConsumers();
  fake::clearEvents();
  fake::clearPrefs();
  fake::sniffRunning = false;
  fake::monitorOnBoot = false;
  trusted::useDemo(false);
  trusted::begin();
  trusted::useDemo(true);  // an empty, RAM-only list for each test
  fakenet::reset();
  normal::useDemo(false);
  normal::begin();
  normal::useDemo(true);   // same for "This is normal"
  devices::begin();
  devices::clear();
  monitor::begin(led);
  monitor::clearAll();
  fake::call("monitor.stop");
  led.setPattern(StatusLed::Pattern::Heartbeat);
  fake::clearEvents();
}

void tearDown() {}

// =============================================================================
// Deauth / disassociation flood
// =============================================================================

void test_deauth_five_in_a_second_is_quiet_six_alerts() {
  deauths(kNetB, 5, 150);
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
  fake::advance(150);
  feed(frames::deauth(fb, kNetB));
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(1, d["alerts"].size());
  JsonObject a = firstAlert(d);
  TEST_ASSERT_EQUAL_STRING("deauth_flood", a["kind"]);
  TEST_ASSERT_EQUAL_STRING("high", a["sev"]);
  TEST_ASSERT_EQUAL_STRING("find_deauth_flood", a["learn"]);
  TEST_ASSERT_EQUAL_STRING(macText(kNetB).c_str(), a["bssid"]);
  TEST_ASSERT_EQUAL_UINT32(6, a["count"]);
  TEST_ASSERT_EQUAL_size_t(1, fake::countEvents("monitor.alert"));
  TEST_ASSERT_EQUAL(StatusLed::Pattern::Alert, led.pattern());
}

void test_deauth_burst_resets_after_a_second() {
  deauths(kNetB, 5, 100);
  fake::advance(1100);
  deauths(kNetB, 5, 100);  // 10 in the window, but no single 1 s burst of 6
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
  fake::advance(1100);
  deauths(kNetB, 2, 100);  // 12 within 15 s
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(1, d["alerts"].size());
  TEST_ASSERT_EQUAL_UINT32(12, firstAlert(d)["count"]);
}

void test_deauth_twelve_in_fifteen_seconds_alerts() {
  deauths(kNetB, 11, 1200);  // slow: never 6 in one second
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
  fake::advance(1200);
  feed(frames::deauth(fb, kNetB));  // 12th at 13.2 s
  TEST_ASSERT_EQUAL_size_t(1, alertCount("deauth_flood"));
}

void test_deauth_eleven_per_window_never_alerts() {
  deauths(kNetB, 11, 1400);  // 11 frames over 14 s
  fake::advance(2000);       // next frame opens a new 15 s window
  deauths(kNetB, 11, 1300);
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

void test_disassoc_counts_like_deauth() {
  deauths(kNetB, 6, 100, sniffer::kDisassoc);
  TEST_ASSERT_EQUAL_size_t(1, alertCount("deauth_flood"));
}

void test_deauth_note_targeted_vs_broadcast() {
  deauths(kNetA, 6, 100, sniffer::kDeauth, kPhone);
  JsonDocument d = alerts();
  std::string note = firstAlert(d)["note"] | "";
  TEST_ASSERT_TRUE_MESSAGE(note.find("aimed at " + macText(kPhone)) != std::string::npos, note.c_str());
  TEST_ASSERT_TRUE(note.find("reason code 7") != std::string::npos);

  deauths(kNetB, 6, 100);
  d = alerts();
  note = firstAlert(d)["note"] | "";  // newest first
  TEST_ASSERT_TRUE_MESSAGE(note.find("sent to every device") != std::string::npos, note.c_str());
}

void test_deauth_on_our_own_hotspot_names_it() {
  deauths(fake::kOurMac, 6, 100);
  JsonDocument d = alerts();
  JsonObject a = firstAlert(d);
  TEST_ASSERT_EQUAL_STRING(fake::kOurSsid, a["ssid"]);
  std::string note = a["note"] | "";
  TEST_ASSERT_EQUAL(0, note.find("DeadPixel's own hotspot"));
}

void test_deauth_alert_carries_known_network_name() {
  feed(frames::beacon(fb, kNetA, "CafeNet", 6, {2}));
  deauths(kNetA, 6, 100);
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_STRING("CafeNet", firstAlert(d)["ssid"]);
}

void test_ongoing_flood_stays_one_alert_and_updates() {
  deauths(kNetB, 6, 100);
  const uint16_t id = monitor::newestId();
  fake::clearEvents();
  for (int burst = 0; burst < 5; ++burst) {
    fake::advance(3000);
    deauths(kNetB, 6, 100);
  }
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(1, d["alerts"].size());
  TEST_ASSERT_EQUAL_UINT16(id, firstAlert(d)["id"]);
  TEST_ASSERT_EQUAL_UINT32(36, firstAlert(d)["count"]);
  // Updates go out at most every 2 s per alert, and say they're updates.
  const size_t updates = fake::countEvents("monitor.alert");
  TEST_ASSERT_TRUE(updates >= 1 && updates <= 5);
  TEST_ASSERT_TRUE(fake::events()[0].json.find("\"update\":true") != std::string::npos);
}

void test_flood_after_two_quiet_minutes_is_a_new_alert() {
  deauths(kNetB, 6, 100);
  fake::advance(121000);
  deauths(kNetB, 6, 100);
  TEST_ASSERT_EQUAL_size_t(2, alertCount("deauth_flood"));
}

void test_flood_forged_across_many_networks() {
  // 10 networks x 4 frames, 300 ms apart: no single network crosses its
  // limits, but 40 frames across 4+ networks within 15 s does.
  for (uint8_t n = 0; n < 10; ++n) {
    const frames::Mac net = mac(0x02, 0x10, n, n);
    deauths(net, 4, 300);
    fake::advance(300);
  }
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(1, d["alerts"].size());
  JsonObject a = firstAlert(d);
  TEST_ASSERT_EQUAL_STRING("deauth_flood", a["kind"]);
  TEST_ASSERT_TRUE(a["bssid"].isNull());
  std::string note = a["note"] | "";
  TEST_ASSERT_TRUE_MESSAGE(note.find("10 networks at once") != std::string::npos, note.c_str());
  TEST_ASSERT_EQUAL_UINT32(40, a["count"]);
}

// =============================================================================
// Karma
// =============================================================================

void karmaAnswers(const uint8_t* bssid, std::initializer_list<const char*> names, uint32_t stepMs,
                  bool own = false) {
  for (const char* n : names) {
    fb.mgmt(sniffer::kProbeResp, kPhone, bssid, bssid).apFixed(100, frames::kCapEss).ssid(n).own(own);
    feed(fb.frame());
    fake::advance(stepMs);
  }
}

void test_karma_three_names_alerts_two_do_not() {
  karmaAnswers(kNetB, {"Airport_Free", "Hotel Lobby"}, 3000);
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
  karmaAnswers(kNetB, {"Pixel Cafe Guest"}, 3000);
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(1, d["alerts"].size());
  JsonObject a = firstAlert(d);
  TEST_ASSERT_EQUAL_STRING("karma", a["kind"]);
  TEST_ASSERT_EQUAL_STRING("high", a["sev"]);
  std::string note = a["note"] | "";
  TEST_ASSERT_TRUE(note.find("Airport_Free") != std::string::npos);
  TEST_ASSERT_TRUE(note.find("Hotel Lobby") != std::string::npos);
  TEST_ASSERT_TRUE(note.find("Pixel Cafe Guest") != std::string::npos);
}

void test_karma_same_name_again_is_normal() {
  karmaAnswers(kNetA, {"Home", "Home", "Home", "Home", "Home"}, 1000);
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

void test_karma_names_spread_over_a_minute_do_not_alert() {
  karmaAnswers(kNetB, {"One", "Two"}, 30000);
  fake::advance(1000);  // third name 61 s after the first
  karmaAnswers(kNetB, {"Three"}, 1000);
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

void test_karma_ignores_blank_names_and_our_hotspot() {
  karmaAnswers(kNetB, {"", "", ""}, 1000);
  karmaAnswers(kNetB, {"A", "B", "C"}, 1000, /*own=*/true);
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

// =============================================================================
// Hotspot clone
// =============================================================================

void test_beacon_with_our_own_address_is_a_clone() {
  fb.mgmt(sniffer::kBeacon, frames::kBroadcast, fake::kOurMac, fake::kOurMac)
      .apFixed(100, frames::kCapEss)
      .ssid(fake::kOurSsid)
      .own();
  feed(fb.frame());
  JsonDocument d = alerts();
  JsonObject a = firstAlert(d);
  TEST_ASSERT_EQUAL_STRING("hotspot_clone", a["kind"]);
  TEST_ASSERT_EQUAL_STRING(macText(fake::kOurMac).c_str(), a["bssid"]);
}

void test_other_radio_using_our_hotspot_name_is_a_clone() {
  fake::sniffRunning = true;
  feed(frames::beacon(fb, kNetB, fake::kOurSsid, 6));
  runCheck();
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(1, d["alerts"].size());
  TEST_ASSERT_EQUAL_STRING("hotspot_clone", firstAlert(d)["kind"]);
  TEST_ASSERT_EQUAL_STRING(macText(kNetB).c_str(), firstAlert(d)["bssid"]);
}

// =============================================================================
// Evil twin (compares networks in the device table every 2 s)
// =============================================================================

void test_open_copy_of_wpa2_network_is_evil_twin() {
  fake::sniffRunning = true;
  feed(frames::beacon(fb, kNetA, "CafeNet", 6, {2}));
  feed(frames::beacon(fb, kNetB, "CafeNet", 11));
  runCheck();
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(1, d["alerts"].size());
  JsonObject a = firstAlert(d);
  TEST_ASSERT_EQUAL_STRING("evil_twin", a["kind"]);
  TEST_ASSERT_EQUAL_STRING(macText(kNetB).c_str(), a["bssid"]);
  std::string note = a["note"] | "";
  TEST_ASSERT_TRUE_MESSAGE(note.find("open copy of a WPA2 network") != std::string::npos, note.c_str());
  TEST_ASSERT_TRUE(note.find(macText(kNetA)) != std::string::npos);
}

void test_wep_copy_of_wpa3_network_is_evil_twin() {
  fake::sniffRunning = true;
  feed(frames::beacon(fb, kNetA, "Lab", 1, {8}));
  feed(frames::beacon(fb, kNetB, "Lab", 1, {}, /*privacy=*/true));
  runCheck();
  JsonDocument d = alerts();
  std::string note = firstAlert(d)["note"] | "";
  TEST_ASSERT_TRUE_MESSAGE(note.find("WEP copy of a WPA3 network") != std::string::npos, note.c_str());
}

void test_owe_transition_pair_is_not_a_twin() {
  fake::sniffRunning = true;
  feed(frames::beacon(fb, kNetA, "Enhanced", 6, {18}));
  feed(frames::beacon(fb, kNetB, "Enhanced", 6));
  runCheck();
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

void test_two_open_networks_with_one_name_are_not_a_twin() {
  fake::sniffRunning = true;
  feed(frames::beacon(fb, kNetA, "Library", 6));
  feed(frames::beacon(fb, kNetB, "Library", 1));
  runCheck();
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

void test_stale_protected_network_does_not_count() {
  fake::sniffRunning = true;
  feed(frames::beacon(fb, kNetA, "CafeNet", 6, {2}));
  fake::advance(31000);  // the WPA2 one is now older than 30 s
  feed(frames::beacon(fb, kNetB, "CafeNet", 11));
  runCheck();
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

void test_table_checks_only_run_while_listening() {
  fake::sniffRunning = false;
  feed(frames::beacon(fb, kNetA, "CafeNet", 6, {2}));
  feed(frames::beacon(fb, kNetB, "CafeNet", 11));
  runCheck();
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

// =============================================================================
// Rogue AP vs the trusted list
// =============================================================================

void test_trust_needs_a_heard_named_network() {
  fake::Result r = fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}");
  TEST_ASSERT_FALSE(r.ok);
  feed(frames::beacon(fb, kNetA, "", 6, {2}));  // hidden
  r = fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}");
  TEST_ASSERT_FALSE(r.ok);
  r = fake::call("trust.add", "{\"bssid\":\"not-a-mac\"}");
  TEST_ASSERT_FALSE(r.ok);
}

void test_rogue_from_other_maker_is_warn_same_maker_is_info() {
  fake::sniffRunning = true;
  feed(frames::beacon(fb, kNetA, "HomeNet", 6, {2}));
  TEST_ASSERT_TRUE(fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}").ok);
  runCheck();
  TEST_ASSERT_EQUAL_size_t(0, alertCount());  // the trusted radio itself is fine

  const frames::Mac other = mac(0x00, 0x99, 0x88, 0x05);
  feed(frames::beacon(fb, other, "HomeNet", 6, {2}));
  const frames::Mac sibling = mac(0x02, 0x11, 0x22, 0x07);  // same maker, local bit set
  feed(frames::beacon(fb, sibling, "HomeNet", 1, {2}));
  runCheck();
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(2, d["alerts"].size());
  for (JsonObject a : d["alerts"].as<JsonArray>()) {
    TEST_ASSERT_EQUAL_STRING("rogue_ap", a["kind"]);
    const bool isSibling = macText(sibling) == (a["bssid"] | "");
    TEST_ASSERT_EQUAL_STRING(isSibling ? "info" : "warn", a["sev"]);
  }
}

void test_trusted_list_is_saved_and_removed_in_nvs() {
  trusted::useDemo(false);
  feed(frames::beacon(fb, kNetA, "HomeNet", 6, {2}));
  TEST_ASSERT_TRUE(fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}").ok);
  TEST_ASSERT_EQUAL_size_t(1, fake::prefStore().count("dp_trust/all"));
  fake::Result l = fake::call("trust.list");
  TEST_ASSERT_EQUAL_STRING("HomeNet", l.out["trusted"][0]["ssid"]);
  TEST_ASSERT_EQUAL(16, l.out["max"].as<int>());
  TEST_ASSERT_TRUE(fake::call("trust.remove", "{\"bssid\":\"00:11:22:00:00:01\"}").ok);
  TEST_ASSERT_EQUAL_size_t(0, fake::prefStore().count("dp_trust/all"));
  trusted::useDemo(true);
}

void test_demo_trusted_list_is_never_saved() {
  feed(frames::beacon(fb, kNetA, "HomeNet", 6, {2}));
  TEST_ASSERT_TRUE(fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}").ok);
  TEST_ASSERT_EQUAL_size_t(0, fake::prefStore().size());
}

// =============================================================================
// What changed: trusted radio fingerprints (docs/what-changed.md, step 1)
// =============================================================================

// n beacons for the trusted radio, 100 ms apart. akms: 2 = WPA2, 8 = WPA3.
void homeBeacons(int n, std::initializer_list<uint8_t> akms, uint8_t ch = 6) {
  for (int i = 0; i < n; ++i) {
    fake::advance(100);
    feed(frames::beacon(fb, kNetA, "HomeNet", ch, akms));
  }
}

void test_trusting_takes_a_fingerprint() {
  fake::sniffRunning = true;
  homeBeacons(1, {8});
  TEST_ASSERT_TRUE(fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}").ok);
  fake::Result l = fake::call("trust.list");
  TEST_ASSERT_EQUAL_STRING("WPA3", l.out["trusted"][0]["normal"]["sec"]);
  TEST_ASSERT_EQUAL(6, l.out["trusted"][0]["normal"]["ch"].as<int>());
  TEST_ASSERT_FALSE(l.out["trusted"][0]["normal"]["wps"].as<bool>());
  fake::Result ap = fake::call("devices.ap", "{\"bssid\":\"00:11:22:00:00:01\"}");
  TEST_ASSERT_EQUAL_STRING("WPA3", ap.out["normal"]["sec"]);
}

void test_security_drop_needs_three_beacons_in_a_row() {
  fake::sniffRunning = true;
  homeBeacons(1, {8});
  TEST_ASSERT_TRUE(fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}").ok);
  homeBeacons(5, {8});
  runCheck();
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
  // Two odd beacons, then normal again: not a change.
  homeBeacons(2, {2});
  homeBeacons(3, {8});
  runCheck();
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
  // Three in a row: the router really dropped to WPA2.
  homeBeacons(3, {2});
  runCheck();
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(1, d["alerts"].size());
  JsonObject a = firstAlert(d);
  TEST_ASSERT_EQUAL_STRING("security_down", a["kind"]);
  TEST_ASSERT_EQUAL_STRING("warn", a["sev"]);
  TEST_ASSERT_EQUAL_STRING("find_security_down", a["learn"]);
  TEST_ASSERT_EQUAL_STRING("security dropped from WPA3 to WPA2", a["note"]);
  // Still WPA2 later: the same alert, not a new one.
  homeBeacons(3, {2});
  runCheck();
  TEST_ASSERT_EQUAL_size_t(1, alertCount());
  fake::Result ap = fake::call("devices.ap", "{\"bssid\":\"00:11:22:00:00:01\"}");
  TEST_ASSERT_EQUAL_STRING("security_down", ap.out["changed"][0]);
}

void test_accept_makes_now_the_normal() {
  fake::sniffRunning = true;
  trusted::useDemo(false);  // the real, saved list
  homeBeacons(1, {8});
  TEST_ASSERT_TRUE(fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}").ok);
  TEST_ASSERT_EQUAL_size_t(1, fake::prefStore().count("dp_trust/fp"));
  homeBeacons(3, {2, 8}, 11);  // mixed mode on another channel
  runCheck();
  TEST_ASSERT_EQUAL_size_t(1, alertCount("security_down"));
  TEST_ASSERT_EQUAL_size_t(1, alertCount("radio_changed"));
  fake::Result r = fake::call("norm.accept", "{\"bssid\":\"00:11:22:00:00:01\"}");
  TEST_ASSERT_TRUE(r.ok);
  TEST_ASSERT_EQUAL_STRING("WPA2/WPA3", r.out["normal"]["sec"]);
  TEST_ASSERT_EQUAL(11, r.out["normal"]["ch"].as<int>());
  // Saved: a reboot (begin again) keeps the new normal.
  trusted::begin();
  fake::Result l = fake::call("trust.list");
  TEST_ASSERT_EQUAL_STRING("WPA2/WPA3", l.out["trusted"][0]["normal"]["sec"]);
  TEST_ASSERT_FALSE(fake::call("norm.accept", "{\"bssid\":\"00:99:22:00:00:01\"}").ok);
  fake::call("trust.remove", "{\"bssid\":\"00:11:22:00:00:01\"}");
  TEST_ASSERT_EQUAL_size_t(0, fake::prefStore().count("dp_trust/fp"));
  trusted::useDemo(true);
}

void test_old_trusted_radio_gets_its_fingerprint_once() {
  fake::sniffRunning = true;
  trusted::useDemo(false);
  homeBeacons(1, {8});
  TEST_ASSERT_TRUE(fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}").ok);
  // Pretend this list came from older firmware: no fp key.
  fake::prefStore().erase("dp_trust/fp");
  trusted::begin();
  TEST_ASSERT_TRUE(fake::call("trust.list").out["trusted"][0]["normal"].isNull());
  homeBeacons(2, {2});
  TEST_ASSERT_EQUAL_size_t(0, fake::prefStore().count("dp_trust/fp"));
  homeBeacons(1, {2});  // third steady beacon: taken and saved
  TEST_ASSERT_EQUAL_size_t(1, fake::prefStore().count("dp_trust/fp"));
  runCheck();
  TEST_ASSERT_EQUAL_size_t(0, alertCount());  // nothing to compare with before
  fake::call("trust.remove", "{\"bssid\":\"00:11:22:00:00:01\"}");
  trusted::useDemo(true);
}

void test_no_change_alerts_while_not_listening() {
  fake::sniffRunning = true;
  homeBeacons(1, {8});
  TEST_ASSERT_TRUE(fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}").ok);
  homeBeacons(3, {2});
  fake::sniffRunning = false;
  runCheck();
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

// =============================================================================
// What changed, step 2: "This is normal" + new networks nearby
// =============================================================================

void test_norm_set_needs_networks_and_counts_new_ones() {
  fake::sniffRunning = true;
  TEST_ASSERT_FALSE(fake::call("norm.set").ok);  // nothing heard yet
  const frames::Mac kNetC = mac(0x00, 0x44, 0x55, 0x03);
  feed(frames::beacon(fb, kNetA, "HomeNet", 6, {2}));
  feed(frames::beacon(fb, kNetB, "Neighbour", 1, {2}));
  fake::Result r = fake::call("norm.set");
  TEST_ASSERT_TRUE(r.ok);
  TEST_ASSERT_TRUE(r.out["set"].as<bool>());
  TEST_ASSERT_EQUAL(2, r.out["networks"].as<int>());
  TEST_ASSERT_EQUAL(0, r.out["new_count"].as<int>());
  fake::clearEvents();
  feed(frames::beacon(fb, kNetC, "NewCafe", 11, {}));
  runCheck();
  TEST_ASSERT_EQUAL_size_t(1, fake::countEvents("norm.changed"));
  runCheck();  // same count: told once
  TEST_ASSERT_EQUAL_size_t(1, fake::countEvents("norm.changed"));
  fake::Result st = fake::call("norm.status");
  TEST_ASSERT_EQUAL(1, st.out["new_count"].as<int>());
  TEST_ASSERT_EQUAL_STRING("NewCafe", st.out["new"][0]["ssid"]);
  TEST_ASSERT_EQUAL_STRING("open", st.out["new"][0]["sec"]);
  TEST_ASSERT_EQUAL_size_t(0, alertCount());  // a counter, not an alert
  // "That's fine": it joins normal.
  TEST_ASSERT_TRUE(fake::call("norm.accept", "{\"bssid\":\"00:44:55:00:00:03\"}").ok);
  TEST_ASSERT_EQUAL(0, fake::call("norm.status").out["new_count"].as<int>());
  // Forget: nothing set, nothing new.
  r = fake::call("norm.forget");
  TEST_ASSERT_FALSE(r.out["set"].as<bool>());
  TEST_ASSERT_EQUAL(0, r.out["new_count"].as<int>());
  TEST_ASSERT_FALSE(fake::call("norm.accept", "{\"bssid\":\"00:44:55:00:00:03\"}").ok);
}

void test_norm_status_pages_new_networks() {
  fake::sniffRunning = true;
  feed(frames::beacon(fb, kNetA, "HomeNet", 6, {2}));
  TEST_ASSERT_TRUE(fake::call("norm.set").ok);
  for (uint8_t i = 0; i < 20; ++i) feed(frames::beacon(fb, mac(0x00, 0x77, 0x00, 0x10 + i), "Busy", 1, {2}));
  fake::Result p1 = fake::call("norm.status");
  TEST_ASSERT_EQUAL(20, p1.out["new_count"].as<int>());
  TEST_ASSERT_EQUAL_size_t(16, p1.out["new"].size());
  TEST_ASSERT_EQUAL(16, p1.out["next"].as<int>());
  fake::Result p2 = fake::call("norm.status", "{\"from\":16}");
  TEST_ASSERT_EQUAL_size_t(4, p2.out["new"].size());
  TEST_ASSERT_TRUE(p2.out["next"].isNull());
}

void test_norm_saved_only_outside_demo_and_survives_reboot() {
  feed(frames::beacon(fb, kNetA, "HomeNet", 6, {2}));
  TEST_ASSERT_TRUE(fake::call("norm.set").ok);
  TEST_ASSERT_EQUAL_size_t(0, fake::prefStore().count("dp_norm/aps"));  // demo list
  normal::useDemo(false);
  TEST_ASSERT_TRUE(fake::call("norm.set").ok);
  TEST_ASSERT_EQUAL_size_t(1, fake::prefStore().count("dp_norm/aps"));
  normal::begin();  // "reboot"
  TEST_ASSERT_TRUE(normal::isSet());
  TEST_ASSERT_TRUE(normal::known(kNetA));
  fake::call("norm.forget");
  TEST_ASSERT_EQUAL_size_t(0, fake::prefStore().count("dp_norm/aps"));
  normal::useDemo(true);
}

void test_norm_status_lists_changed_trusted_radio() {
  fake::sniffRunning = true;
  homeBeacons(1, {8});
  TEST_ASSERT_TRUE(fake::call("trust.add", "{\"bssid\":\"00:11:22:00:00:01\"}").ok);
  TEST_ASSERT_EQUAL_size_t(0, fake::call("norm.status").out["changes"].size());
  homeBeacons(3, {2});
  fake::Result st = fake::call("norm.status");
  TEST_ASSERT_EQUAL(1, st.out["trusted"].as<int>());
  TEST_ASSERT_EQUAL_STRING("HomeNet", st.out["changes"][0]["ssid"]);
  TEST_ASSERT_EQUAL_STRING("security_down", st.out["changes"][0]["changed"][0]);
}

// =============================================================================
// What changed, step 3: normal devices on your network
// =============================================================================

void test_lan_all_mine_then_new_device_alerts_once() {
  normal::useDemo(false);  // the device list is the real, saved one
  const frames::Mac laptop = mac(0x00, 0x1b, 0x63, 0x01), tv = mac(0x00, 0x26, 0x18, 0x02);
  const frames::Mac phone = mac(0x02, 0x55, 0x66, 0x03);  // private address
  TEST_ASSERT_FALSE(fake::call("norm.set", "{\"lan\":true}").ok);  // not joined
  fakenet::joined = true;
  TEST_ASSERT_FALSE(fake::call("norm.set", "{\"lan\":true}").ok);  // nothing heard
  fakenet::macs = {{laptop.b[0], laptop.b[1], laptop.b[2], laptop.b[3], laptop.b[4], laptop.b[5]},
                   {tv.b[0], tv.b[1], tv.b[2], tv.b[3], tv.b[4], tv.b[5]}};
  fake::Result r = fake::call("norm.set", "{\"lan\":true}");
  TEST_ASSERT_TRUE(r.ok);
  TEST_ASSERT_EQUAL(2, r.out["lan"]["devices"].as<int>());
  TEST_ASSERT_EQUAL_STRING("HomeNet", r.out["lan"]["ssid"]);
  TEST_ASSERT_EQUAL_size_t(1, fake::prefStore().count("dp_norm/lan"));
  TEST_ASSERT_FALSE(normal::lanIsNew(laptop));
  TEST_ASSERT_TRUE(normal::lanIsNew(phone));
  normal::onLanDevice(laptop, "Laptop maker");
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
  normal::onLanDevice(phone, "");
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(1, d["alerts"].size());
  JsonObject a = firstAlert(d);
  TEST_ASSERT_EQUAL_STRING("new_lan_device", a["kind"]);
  TEST_ASSERT_EQUAL_STRING("info", a["sev"]);
  TEST_ASSERT_EQUAL_STRING("HomeNet", a["ssid"]);
  TEST_ASSERT_TRUE(std::string(a["note"] | "").find("private") != std::string::npos);
  normal::onLanDevice(phone, "");  // heard again: still one alert
  TEST_ASSERT_EQUAL_size_t(1, alertCount());
  // "Mine": it joins normal devices.
  TEST_ASSERT_TRUE(fake::call("norm.accept", "{\"mac\":\"02:55:66:00:00:03\"}").ok);
  TEST_ASSERT_FALSE(normal::lanIsNew(phone));
  // Kept across a reboot.
  normal::begin();
  TEST_ASSERT_EQUAL(3, fake::call("norm.status").out["lan"]["devices"].as<int>());
  // Forget the devices only: the networks list stays.
  feed(frames::beacon(fb, kNetA, "HomeNet", 6, {2}));
  TEST_ASSERT_TRUE(fake::call("norm.set").ok);
  fake::call("norm.forget", "{\"lan\":true}");
  TEST_ASSERT_EQUAL_size_t(0, fake::prefStore().count("dp_norm/lan"));
  TEST_ASSERT_EQUAL_size_t(1, fake::prefStore().count("dp_norm/aps"));
  fake::call("norm.forget");
  normal::useDemo(true);
}

void test_lan_list_only_counts_on_its_own_network() {
  normal::useDemo(false);
  const frames::Mac laptop = mac(0x00, 0x1b, 0x63, 0x01), stranger = mac(0x00, 0x99, 0x99, 0x09);
  fakenet::joined = true;
  fakenet::macs = {{laptop.b[0], laptop.b[1], laptop.b[2], laptop.b[3], laptop.b[4], laptop.b[5]}};
  TEST_ASSERT_TRUE(fake::call("norm.set", "{\"lan\":true}").ok);
  fakenet::ssid = "CafeWiFi";  // somewhere else
  TEST_ASSERT_FALSE(normal::lanIsNew(stranger));
  normal::onLanDevice(stranger, "Someone");
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
  TEST_ASSERT_FALSE(fake::call("norm.status").out["lan"]["here"].as<bool>());
  TEST_ASSERT_FALSE(fake::call("norm.accept", "{\"mac\":\"00:99:99:00:00:09\"}").ok);
  fakenet::joined = false;
  TEST_ASSERT_FALSE(normal::lanIsNew(stranger));
  fake::call("norm.forget");
  normal::useDemo(true);
}

void test_lan_first_mine_starts_the_list() {
  fakenet::joined = true;
  TEST_ASSERT_TRUE(fake::call("norm.accept", "{\"mac\":\"00:1b:63:00:00:01\"}").ok);
  fake::Result st = fake::call("norm.status");
  TEST_ASSERT_TRUE(st.out["lan"]["set"].as<bool>());
  TEST_ASSERT_EQUAL(1, st.out["lan"]["devices"].as<int>());
  TEST_ASSERT_FALSE(fake::call("norm.accept", "{\"mac\":\"bad\"}").ok);
}

// =============================================================================
// Alert list: order, read/unread, dismiss, clear, size limit, demo alerts
// =============================================================================

void test_alerts_newest_first_with_learn_keys() {
  deauths(kNetB, 6, 100);
  fake::advance(1000);
  karmaAnswers(kNetA, {"x", "y", "z"}, 100);
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(2, d["alerts"].size());
  TEST_ASSERT_EQUAL_STRING("karma", d["alerts"][0]["kind"]);
  TEST_ASSERT_EQUAL_STRING("find_karma", d["alerts"][0]["learn"]);
  TEST_ASSERT_EQUAL_STRING("deauth_flood", d["alerts"][1]["kind"]);
  TEST_ASSERT_EQUAL_UINT16(d["alerts"][0]["id"].as<uint16_t>(), monitor::newestId());
}

void test_ack_marks_read_and_calms_the_led() {
  deauths(kNetB, 6, 100);
  TEST_ASSERT_EQUAL_size_t(1, monitor::unreadCount());
  TEST_ASSERT_EQUAL(StatusLed::Pattern::Alert, led.pattern());
  fake::Result r = fake::call("monitor.ack");
  TEST_ASSERT_TRUE(r.ok);
  TEST_ASSERT_EQUAL_size_t(0, monitor::unreadCount());
  TEST_ASSERT_EQUAL(0, r.out["unread"].as<int>());
  TEST_ASSERT_EQUAL(StatusLed::Pattern::Heartbeat, led.pattern());
}

void test_dismissed_alert_stays_hidden_while_attack_continues() {
  deauths(kNetB, 6, 100);
  const uint16_t id = monitor::newestId();
  char p[32];
  snprintf(p, sizeof(p), "{\"id\":%u}", id);
  TEST_ASSERT_TRUE(fake::call("monitor.dismiss", p).ok);
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
  TEST_ASSERT_EQUAL_UINT16(0, monitor::newestId());
  fake::clearEvents();
  fake::advance(60000);
  deauths(kNetB, 6, 100);  // still going: stays dismissed, no new buzz
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
  TEST_ASSERT_EQUAL_size_t(0, fake::countEvents("monitor.alert"));
  fake::advance(121000);   // two quiet minutes, then it starts again
  deauths(kNetB, 6, 100);
  TEST_ASSERT_EQUAL_size_t(1, alertCount());
}

void test_clear_hides_everything() {
  deauths(kNetB, 6, 100);
  karmaAnswers(kNetA, {"x", "y", "z"}, 100);
  fake::Result r = fake::call("monitor.clear");
  TEST_ASSERT_EQUAL(0, r.out["total"].as<int>());
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

void test_alert_list_keeps_twenty_dropping_the_quietest() {
  for (uint8_t i = 0; i < 25; ++i) {
    const frames::Mac tag = mac(0xC2, 0x00, 0x00, i);
    monitor::trackerAlert(tag, "Apple Find My tracker", -60, 10);
    fake::advance(1000);
  }
  JsonDocument d = alerts();
  TEST_ASSERT_EQUAL_size_t(20, d["alerts"].size());
  // The five heard longest ago (last byte 0..4) were replaced.
  for (JsonObject a : d["alerts"].as<JsonArray>()) {
    const std::string b = a["bssid"] | "";
    for (uint8_t i = 0; i < 5; ++i) TEST_ASSERT_TRUE(b != macText(mac(0xC2, 0x00, 0x00, i)));
  }
}

void test_tracker_alert_shape() {
  const frames::Mac tag = mac(0xC2, 0x12, 0x34, 0x56);
  monitor::trackerAlert(tag, "Apple Find My tracker", -61, 12);
  JsonDocument d = alerts();
  JsonObject a = firstAlert(d);
  TEST_ASSERT_EQUAL_STRING("tracker", a["kind"]);
  TEST_ASSERT_EQUAL_STRING("warn", a["sev"]);
  TEST_ASSERT_EQUAL_STRING("Apple Find My tracker", a["ssid"]);
  TEST_ASSERT_TRUE(a["ch"].isNull());  // Bluetooth, not a WiFi channel
  std::string note = a["note"] | "";
  TEST_ASSERT_TRUE(note.find("12 min") != std::string::npos);
  // Raised again while it stays: same alert, not a new one.
  fake::advance(5000);
  monitor::trackerAlert(tag, "Apple Find My tracker", -60, 12);
  TEST_ASSERT_EQUAL_size_t(1, alertCount());
}

void test_monitor_test_raises_labelled_demo_alerts() {
  const char* kinds[] = {"deauth_flood", "evil_twin", "rogue_ap", "hotspot_clone", "karma",
                         "security_down", "security_up", "wps_on", "radio_changed", "new_lan_device"};
  for (const char* k : kinds) {
    fake::advance(1000);  // so "newest first" is well defined
    char p[48];
    snprintf(p, sizeof(p), "{\"kind\":\"%s\"}", k);
    fake::Result r = fake::call("monitor.test", p);
    TEST_ASSERT_TRUE_MESSAGE(r.ok, k);
    TEST_ASSERT_EQUAL_size_t(1, alertCount(k));
    JsonDocument d = alerts();
    std::string note = firstAlert(d)["note"] | "";
    TEST_ASSERT_EQUAL_MESSAGE(0, note.find("DEMO, not real"), k);
  }
  // A second demo of the same kind is a fresh alert (so buzz can be retried).
  fake::call("monitor.test", "{\"kind\":\"deauth_flood\"}");
  TEST_ASSERT_EQUAL_size_t(2, alertCount("deauth_flood"));
  TEST_ASSERT_FALSE(fake::call("monitor.test", "{\"kind\":\"jam\"}").ok);
}

void test_clear_all_forgets_alerts_and_counts() {
  deauths(kNetB, 5, 100);
  monitor::clearAll();
  feed(frames::deauth(fb, kNetB));  // would have been the 6th
  TEST_ASSERT_EQUAL_size_t(0, alertCount());
}

// =============================================================================
// Monitor mode
// =============================================================================

void test_monitor_start_listens_and_resumes_after_a_stop() {
  fake::Result r = fake::call("monitor.start");
  TEST_ASSERT_TRUE(r.ok);
  TEST_ASSERT_TRUE(r.out["armed"].as<bool>());
  TEST_ASSERT_TRUE(fake::sniffRunning);
  TEST_ASSERT_TRUE(fake::sniffConfig.sweep);
  TEST_ASSERT_TRUE(monitor::armed());

  fake::sniffRunning = false;  // e.g. a WiFi scan borrowed the radio
  monitor::update();
  fake::advance(1500);
  monitor::update();
  TEST_ASSERT_FALSE(fake::sniffRunning);  // waits 2 s before resuming
  fake::advance(600);
  monitor::update();
  TEST_ASSERT_TRUE(fake::sniffRunning);

  r = fake::call("monitor.stop");
  TEST_ASSERT_FALSE(r.out["armed"].as<bool>());
  TEST_ASSERT_FALSE(fake::sniffRunning);  // it started the listener, so it stops it
}

void test_monitor_stop_leaves_a_listener_it_did_not_start() {
  fake::sniffRunning = true;  // started from the Monitor tab
  fake::call("monitor.start");
  fake::call("monitor.stop");
  TEST_ASSERT_TRUE(fake::sniffRunning);
}

void test_monitor_boot_setting() {
  TEST_ASSERT_FALSE(fake::call("monitor.boot", "{}").ok);
  fake::Result r = fake::call("monitor.boot", "{\"on\":true}");
  TEST_ASSERT_TRUE(r.ok);
  TEST_ASSERT_TRUE(fake::monitorOnBoot);
  TEST_ASSERT_TRUE(r.out["boot"].as<bool>());
  fake::call("monitor.boot", "{\"on\":false}");
  TEST_ASSERT_FALSE(fake::monitorOnBoot);
}

void test_status_reports_thresholds() {
  fake::Result r = fake::call("monitor.status");
  TEST_ASSERT_EQUAL(12, r.out["deauth_limit"].as<int>());
  TEST_ASSERT_EQUAL(15, r.out["deauth_window_s"].as<int>());
  TEST_ASSERT_EQUAL(6, r.out["deauth_burst"].as<int>());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_deauth_five_in_a_second_is_quiet_six_alerts);
  RUN_TEST(test_deauth_burst_resets_after_a_second);
  RUN_TEST(test_deauth_twelve_in_fifteen_seconds_alerts);
  RUN_TEST(test_deauth_eleven_per_window_never_alerts);
  RUN_TEST(test_disassoc_counts_like_deauth);
  RUN_TEST(test_deauth_note_targeted_vs_broadcast);
  RUN_TEST(test_deauth_on_our_own_hotspot_names_it);
  RUN_TEST(test_deauth_alert_carries_known_network_name);
  RUN_TEST(test_ongoing_flood_stays_one_alert_and_updates);
  RUN_TEST(test_flood_after_two_quiet_minutes_is_a_new_alert);
  RUN_TEST(test_flood_forged_across_many_networks);
  RUN_TEST(test_karma_three_names_alerts_two_do_not);
  RUN_TEST(test_karma_same_name_again_is_normal);
  RUN_TEST(test_karma_names_spread_over_a_minute_do_not_alert);
  RUN_TEST(test_karma_ignores_blank_names_and_our_hotspot);
  RUN_TEST(test_beacon_with_our_own_address_is_a_clone);
  RUN_TEST(test_other_radio_using_our_hotspot_name_is_a_clone);
  RUN_TEST(test_open_copy_of_wpa2_network_is_evil_twin);
  RUN_TEST(test_wep_copy_of_wpa3_network_is_evil_twin);
  RUN_TEST(test_owe_transition_pair_is_not_a_twin);
  RUN_TEST(test_two_open_networks_with_one_name_are_not_a_twin);
  RUN_TEST(test_stale_protected_network_does_not_count);
  RUN_TEST(test_table_checks_only_run_while_listening);
  RUN_TEST(test_trust_needs_a_heard_named_network);
  RUN_TEST(test_rogue_from_other_maker_is_warn_same_maker_is_info);
  RUN_TEST(test_trusted_list_is_saved_and_removed_in_nvs);
  RUN_TEST(test_demo_trusted_list_is_never_saved);
  RUN_TEST(test_trusting_takes_a_fingerprint);
  RUN_TEST(test_security_drop_needs_three_beacons_in_a_row);
  RUN_TEST(test_accept_makes_now_the_normal);
  RUN_TEST(test_old_trusted_radio_gets_its_fingerprint_once);
  RUN_TEST(test_no_change_alerts_while_not_listening);
  RUN_TEST(test_norm_set_needs_networks_and_counts_new_ones);
  RUN_TEST(test_norm_status_pages_new_networks);
  RUN_TEST(test_norm_saved_only_outside_demo_and_survives_reboot);
  RUN_TEST(test_norm_status_lists_changed_trusted_radio);
  RUN_TEST(test_lan_all_mine_then_new_device_alerts_once);
  RUN_TEST(test_lan_list_only_counts_on_its_own_network);
  RUN_TEST(test_lan_first_mine_starts_the_list);
  RUN_TEST(test_alerts_newest_first_with_learn_keys);
  RUN_TEST(test_ack_marks_read_and_calms_the_led);
  RUN_TEST(test_dismissed_alert_stays_hidden_while_attack_continues);
  RUN_TEST(test_clear_hides_everything);
  RUN_TEST(test_alert_list_keeps_twenty_dropping_the_quietest);
  RUN_TEST(test_tracker_alert_shape);
  RUN_TEST(test_monitor_test_raises_labelled_demo_alerts);
  RUN_TEST(test_clear_all_forgets_alerts_and_counts);
  RUN_TEST(test_monitor_start_listens_and_resumes_after_a_stop);
  RUN_TEST(test_monitor_stop_leaves_a_listener_it_did_not_start);
  RUN_TEST(test_monitor_boot_setting);
  RUN_TEST(test_status_reports_thresholds);
  return UNITY_END();
}
