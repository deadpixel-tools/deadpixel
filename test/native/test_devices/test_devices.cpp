// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// Stage 4: the device table (devices.*): beacon inspector, probe sniffer,
// client map, hidden SSID reveal, and the table limits.
// Host-side only:  pio test -e native

#include <unity.h>

#include "core/recon/devices.cpp"
#include "core/recon/fingerprint.cpp"
#include "core/trusted.cpp"
#include "fakes.cpp"
#include "frames.h"

using frames::Builder;
using frames::mac;

namespace {

Builder fb;
const frames::Mac kAp = mac(0x00, 0x11, 0x22, 0x01);
const frames::Mac kAp2 = mac(0x00, 0x11, 0x22, 0x02);
const frames::Mac kPhone = mac(0x02, 0xcc, 0xdd, 0x09);
const frames::Mac kLaptop = mac(0x00, 0x44, 0x55, 0x0a);

void feed(const sniffer::Frame& f) { fake::feed(f); }

JsonDocument inspect(const char* bssid) {
  char p[64];
  snprintf(p, sizeof(p), "{\"bssid\":\"%s\"}", bssid);
  fake::Result r = fake::call("devices.ap", p);
  TEST_ASSERT_TRUE_MESSAGE(r.ok, r.error.c_str());
  return std::move(r.out);
}

// One page of devices.list.
JsonDocument page(uint32_t since, uint32_t from) {
  char p[48];
  snprintf(p, sizeof(p), "{\"since\":%u,\"from\":%u}", since, from);
  return fake::call("devices.list", p).out;
}

// The whole list: follows "next" like the phone does and joins the pages.
JsonDocument list(uint32_t since = 0) {
  JsonDocument all = page(since, 0);
  JsonVariant next = all["next"];
  while (!next.isNull()) {
    JsonDocument more = page(since, next.as<uint32_t>());
    for (JsonVariant a : more["aps"].as<JsonArray>()) all["aps"].add(a);
    for (JsonVariant c : more["clients"].as<JsonArray>()) all["clients"].add(c);
    all["next"] = more["next"];
    next = all["next"];
  }
  all.remove("next");
  return all;
}

JsonObject clientIn(JsonDocument& d, const char* m) {
  for (JsonObject c : d["clients"].as<JsonArray>()) if (strcmp(c["mac"] | "", m) == 0) return c;
  return JsonObject();
}

bool has(JsonArrayConst a, const char* s) {
  for (const char* v : a) if (strcmp(v, s) == 0) return true;
  return false;
}

}  // namespace

void setUp() {
  fake::advance(60000);
  fake::clearConsumers();
  fake::clearEvents();
  devices::begin();
  devices::clear();
}
void tearDown() {}

// --- Beacon inspector ---------------------------------------------------------

void test_beacon_inspector_reads_every_field() {
  const uint8_t rates[] = {0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24};
  const uint8_t ext[] = {0x30, 0x48, 0x60, 0x6c};
  const uint8_t ht[26] = {0x2c, 0x01};
  const uint8_t country[] = {'G', 'B', ' '};
  const uint8_t wps[] = {0x00, 0x50, 0xf2, 4, 0x10, 0x4a, 0x00, 0x01, 0x10};
  const uint8_t he[] = {35, 0, 0, 0};
  fb.mgmt(sniffer::kBeacon, frames::kBroadcast, kAp, kAp)
      .on(11).rssi(-47)
      .apFixed(100, frames::kCapEss | frames::kCapPrivacy)
      .ssid("Lab-Net")
      .ie(1, rates, sizeof(rates))
      .channelIe(6)  // the AP's real channel beats where we heard it
      .ie(7, country, sizeof(country))
      .ie(45, ht, sizeof(ht))
      .rsn({2, 8}, 0x0080)  // WPA2 + WPA3, PMF optional
      .ie(50, ext, sizeof(ext))
      .ie(221, wps, sizeof(wps))
      .ie(255, he, sizeof(he));
  feed(fb.frame());

  JsonDocument d = inspect("00:11:22:00:00:01");
  TEST_ASSERT_EQUAL_STRING("Lab-Net", d["ssid"]);
  TEST_ASSERT_EQUAL(6, d["ch"].as<int>());
  TEST_ASSERT_EQUAL(-47, d["rssi"].as<int>());
  TEST_ASSERT_TRUE(has(d["sec"], "WPA2/3"));
  TEST_ASSERT_EQUAL_STRING("optional", d["pmf"]);
  TEST_ASSERT_TRUE(d["wps"].as<bool>());
  TEST_ASSERT_EQUAL_FLOAT(54.0, d["max_mbps"].as<float>());
  TEST_ASSERT_TRUE(has(d["phy"], "g"));
  TEST_ASSERT_TRUE(has(d["phy"], "n"));
  TEST_ASSERT_TRUE(has(d["phy"], "ax"));
  TEST_ASSERT_EQUAL_STRING("GB", d["country"]);
  TEST_ASSERT_EQUAL(102, d["interval_ms"].as<int>());  // 100 TU = 102.4 ms
  TEST_ASSERT_EQUAL(1, d["beacons"].as<int>());
  TEST_ASSERT_EQUAL(7, d["ssid_len"].as<int>());
}

// The security list shown for a beacon with these RSN key-management types.
JsonDocument secOf(uint8_t n, std::initializer_list<uint8_t> akms, bool privacy) {
  const frames::Mac b = mac(0x00, 0x22, 0x33, n);
  feed(frames::beacon(fb, b, "Net", 1, akms, privacy));
  char m[18];
  frames::macStr(b, m);
  JsonDocument d = inspect(m);
  JsonDocument out;
  out.set(d["sec"]);
  return out;
}

void test_security_labels() {
  TEST_ASSERT_TRUE(has(secOf(1, {}, false).as<JsonArrayConst>(), "open"));
  TEST_ASSERT_TRUE(has(secOf(2, {}, true).as<JsonArrayConst>(), "WEP"));
  TEST_ASSERT_TRUE(has(secOf(3, {2}, true).as<JsonArrayConst>(), "WPA2"));
  TEST_ASSERT_TRUE(has(secOf(4, {2, 8}, true).as<JsonArrayConst>(), "WPA2/3"));  // transition mode
  TEST_ASSERT_TRUE(has(secOf(5, {1}, true).as<JsonArrayConst>(), "Enterprise"));
  // WPA (version 1) is a Microsoft vendor element, not RSN.
  const uint8_t wpa[] = {0x00, 0x50, 0xf2, 1, 1, 0};
  fb.mgmt(sniffer::kBeacon, frames::kBroadcast, kAp2, kAp2).apFixed(100, frames::kCapEss | frames::kCapPrivacy)
      .ssid("Old").ie(221, wpa, sizeof(wpa));
  feed(fb.frame());
  JsonDocument d = inspect("00:11:22:00:00:02");
  TEST_ASSERT_TRUE(has(d["sec"], "WPA"));
  TEST_ASSERT_FALSE(has(d["sec"], "WEP"));
}

// A WPA3-only network (SAE key management, no PSK) should read "WPA3", not
// "WPA2/3": a phone that only speaks WPA2 can't join it.
void test_security_wpa3_only_is_not_labelled_wpa2() {
  JsonDocument s = secOf(6, {8}, true);
  TEST_ASSERT_TRUE(has(s.as<JsonArrayConst>(), "WPA3"));
  TEST_ASSERT_FALSE(has(s.as<JsonArrayConst>(), "WPA2/3"));
  TEST_ASSERT_FALSE(has(s.as<JsonArrayConst>(), "WPA2"));
}

// An OWE ("Enhanced Open") network has an RSN element too, but no password.
// It should read "OWE", not "WPA2".
void test_security_owe_only_is_not_labelled_wpa2() {
  JsonDocument s = secOf(7, {18}, false);
  TEST_ASSERT_TRUE(has(s.as<JsonArrayConst>(), "OWE"));
  TEST_ASSERT_FALSE(has(s.as<JsonArrayConst>(), "WPA2"));
}

void test_pmf_required() {
  fb.mgmt(sniffer::kBeacon, frames::kBroadcast, kAp, kAp).apFixed(100, frames::kCapEss | frames::kCapPrivacy)
      .ssid("Grid").rsn({8}, 0x00C0);
  feed(fb.frame());
  TEST_ASSERT_EQUAL_STRING("required", inspect("00:11:22:00:00:01")["pmf"]);
}

void test_unknown_or_bad_bssid_is_an_error() {
  TEST_ASSERT_FALSE(fake::call("devices.ap", "{\"bssid\":\"00:00:00:00:00:99\"}").ok);
  TEST_ASSERT_FALSE(fake::call("devices.ap", "{\"bssid\":\"zz\"}").ok);
}

void test_own_hotspot_frames_are_ignored() {
  fb.mgmt(sniffer::kBeacon, frames::kBroadcast, kAp, kAp).apFixed(100, frames::kCapEss).ssid("X").own();
  feed(fb.frame());
  TEST_ASSERT_EQUAL_size_t(0, list()["aps"].size());
}

// --- Hidden SSID reveal -----------------------------------------------------------

void test_hidden_network_revealed_by_probe_response() {
  feed(frames::beacon(fb, kAp, "", 6, {2}));
  JsonDocument d = list();
  TEST_ASSERT_TRUE(d["aps"][0]["hidden"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("", d["aps"][0]["ssid"]);

  feed(frames::probeResponse(fb, kAp, kPhone, "Backstage", 6));
  d = list();
  TEST_ASSERT_EQUAL_STRING("Backstage", d["aps"][0]["ssid"]);
  TEST_ASSERT_EQUAL_STRING("probe response", d["aps"][0]["revealed"]);
  TEST_ASSERT_EQUAL_size_t(1, fake::countEvents("devices.reveal"));
  // More hidden beacons don't wipe the learned name.
  feed(frames::beacon(fb, kAp, "", 6, {2}));
  TEST_ASSERT_EQUAL_STRING("Backstage", list()["aps"][0]["ssid"]);
}

void test_hidden_network_revealed_by_association() {
  feed(frames::beacon(fb, kAp, "", 6, {2}));
  fb.mgmt(sniffer::kAssocReq, kAp, kPhone, kAp).put16(0x0431).put16(10).ssid("SecretLab");
  feed(fb.frame());
  JsonDocument d = list();
  TEST_ASSERT_EQUAL_STRING("SecretLab", d["aps"][0]["ssid"]);
  TEST_ASSERT_EQUAL_STRING("association", d["aps"][0]["revealed"]);
  JsonObject c = clientIn(d, "02:cc:dd:00:00:09");
  TEST_ASSERT_FALSE(c.isNull());
  TEST_ASSERT_EQUAL_STRING("00:11:22:00:00:01", c["bssid"]);
}

void test_zero_filled_name_counts_as_hidden() {
  const uint8_t zeros[6] = {0};
  fb.mgmt(sniffer::kBeacon, frames::kBroadcast, kAp, kAp).apFixed(100, frames::kCapEss).ie(0, zeros, 6);
  feed(fb.frame());
  JsonDocument d = inspect("00:11:22:00:00:01");
  TEST_ASSERT_TRUE(d["hidden"].as<bool>());
  TEST_ASSERT_EQUAL(6, d["ssid_len"].as<int>());
}

// Names are raw bytes from the air. A Latin-1 "Café" (0xE9 alone isn't
// UTF-8) must reach the phone as valid text, or the browser drops the link.
void test_non_utf8_names_become_safe_text() {
  const uint8_t latin1[] = {'C', 'a', 'f', 0xE9, 0x07};
  fb.mgmt(sniffer::kBeacon, frames::kBroadcast, kAp, kAp).apFixed(100, frames::kCapEss).ie(0, latin1, 5);
  feed(fb.frame());
  TEST_ASSERT_EQUAL_STRING("Caf??", inspect("00:11:22:00:00:01")["ssid"]);
  fb.mgmt(sniffer::kProbeReq, frames::kBroadcast, kPhone, frames::kBroadcast).on(3).ie(0, latin1, 5);
  feed(fb.frame());
  JsonDocument d = list();
  JsonObject c = clientIn(d, "02:cc:dd:00:00:09");
  TEST_ASSERT_EQUAL_STRING("Caf??", c["probed"][0]);
}

// --- Probe sniffer -----------------------------------------------------------------

void probe(const uint8_t* who, const char* name) {
  fb.mgmt(sniffer::kProbeReq, frames::kBroadcast, who, frames::kBroadcast).on(3).ssid(name);
  feed(fb.frame());
}

void test_probe_sniffer_keeps_four_names_and_counts_wildcards() {
  probe(kPhone, "Home");
  probe(kPhone, "Home");  // repeats aren't stored twice
  probe(kPhone, "Work");
  probe(kPhone, "");      // "any network?"
  probe(kPhone, "Gym");
  probe(kPhone, "Cafe");
  probe(kPhone, "Airport");  // fifth name replaces the oldest
  JsonDocument d = list();
  JsonObject c = clientIn(d, "02:cc:dd:00:00:09");
  TEST_ASSERT_EQUAL(7, c["probes"].as<int>());
  TEST_ASSERT_EQUAL(1, c["wildcard"].as<int>());
  TEST_ASSERT_EQUAL_size_t(4, c["probed"].size());
  TEST_ASSERT_TRUE(has(c["probed"], "Airport"));
  TEST_ASSERT_FALSE(has(c["probed"], "Home"));
  TEST_ASSERT_TRUE(c["rand"].as<bool>());  // private (locally administered) address
  TEST_ASSERT_EQUAL(3, c["ch"].as<int>());
}

// --- Client map -----------------------------------------------------------------------

void test_data_frames_link_clients_to_their_network() {
  feed(frames::beacon(fb, kAp, "Lab-Net", 6, {2}));
  fb.data(true, false, kAp, kLaptop, kAp).rssi(-55);  // laptop -> AP
  feed(fb.frame());
  fb.data(false, true, kPhone, kAp, kAp).rssi(-40);   // AP -> phone
  feed(fb.frame());
  JsonDocument d = list();
  TEST_ASSERT_EQUAL(2, d["aps"][0]["clients"].as<int>());
  JsonObject laptop = clientIn(d, "00:44:55:00:00:0a");
  TEST_ASSERT_EQUAL_STRING("Lab-Net", laptop["ssid"]);
  TEST_ASSERT_EQUAL(-55, laptop["rssi"].as<int>());
  JsonObject phone = clientIn(d, "02:cc:dd:00:00:09");
  TEST_ASSERT_TRUE(phone["rssi"].isNull());  // only frames it sent tell its signal
  JsonDocument ap = inspect("00:11:22:00:00:01");
  TEST_ASSERT_EQUAL_size_t(2, ap["client_list"].size());
}

void test_broadcast_and_mesh_data_frames_are_ignored() {
  fb.data(false, true, frames::kBroadcast, kAp, kAp);  // AP -> everyone
  feed(fb.frame());
  fb.data(true, true, kAp, kAp2, kAp);                 // WDS / mesh relay
  feed(fb.frame());
  TEST_ASSERT_EQUAL_size_t(0, list()["clients"].size());
}

void test_hunt_channel_lookup() {
  feed(frames::beacon(fb, kAp, "Lab-Net", 6, {2}));
  fb.data(true, false, kAp, kLaptop, kAp).on(1);  // heard off-channel
  feed(fb.frame());
  bool isAp = false;
  TEST_ASSERT_EQUAL_UINT8(6, devices::channelOf(kAp, isAp));
  TEST_ASSERT_TRUE(isAp);
  TEST_ASSERT_EQUAL_UINT8(6, devices::channelOf(kLaptop, isAp));  // its AP's channel wins
  TEST_ASSERT_FALSE(isAp);
  TEST_ASSERT_EQUAL_UINT8(0, devices::channelOf(kAp2, isAp));
}

// --- Limits and the "since" filter ---------------------------------------------------

void test_list_since_returns_only_changes() {
  feed(frames::beacon(fb, kAp, "Old", 1));
  const uint32_t mark = millis();
  fake::advance(1000);
  feed(frames::beacon(fb, kAp2, "New", 1));
  JsonDocument d = list(mark);
  TEST_ASSERT_EQUAL_size_t(1, d["aps"].size());
  TEST_ASSERT_EQUAL_STRING("New", d["aps"][0]["ssid"]);
}

void test_ap_table_full_replaces_least_recent() {
  for (uint32_t i = 0; i < devices::kMaxAps + 3; ++i) {
    const frames::Mac b = {{0x00, 0x33, 0x44, static_cast<uint8_t>(i >> 8), 0x00, static_cast<uint8_t>(i)}};
    feed(frames::beacon(fb, b, "N", 1));
    fake::advance(10);
  }
  JsonDocument d = list();
  TEST_ASSERT_EQUAL_size_t(devices::kMaxAps, d["aps"].size());
  TEST_ASSERT_TRUE(d["evicted"].as<int>() >= 3);
  for (JsonObject a : d["aps"].as<JsonArray>()) {
    TEST_ASSERT_TRUE(strcmp(a["bssid"] | "", "00:33:44:00:00:00") != 0);  // the first one is gone
  }
}

void test_list_is_paged() {
  for (uint32_t i = 0; i < 20; ++i) {
    const frames::Mac b = {{0x00, 0x33, 0x44, 0x00, 0x01, static_cast<uint8_t>(i)}};
    feed(frames::beacon(fb, b, "N", 1));
  }
  probe(kPhone, "X");
  JsonDocument p1 = page(0, 0);
  TEST_ASSERT_EQUAL_size_t(16, p1["aps"].size());
  TEST_ASSERT_EQUAL_size_t(0, p1["clients"].size());
  TEST_ASSERT_FALSE(p1["next"].isNull());
  JsonDocument p2 = page(0, p1["next"].as<uint32_t>());
  TEST_ASSERT_EQUAL_size_t(4, p2["aps"].size());
  TEST_ASSERT_EQUAL_size_t(1, p2["clients"].size());
  TEST_ASSERT_TRUE(p2["next"].isNull());
  // Joined, nothing is lost or repeated.
  JsonDocument d = list();
  TEST_ASSERT_EQUAL_size_t(20, d["aps"].size());
  TEST_ASSERT_EQUAL_size_t(1, d["clients"].size());
}

void test_clear_forgets_everything() {
  feed(frames::beacon(fb, kAp, "A", 1));
  probe(kPhone, "X");
  TEST_ASSERT_TRUE(fake::call("devices.clear").ok);
  JsonDocument d = list();
  TEST_ASSERT_EQUAL_size_t(0, d["aps"].size());
  TEST_ASSERT_EQUAL_size_t(0, d["clients"].size());
}

// --- Robustness -------------------------------------------------------------------------

void test_truncated_and_random_frames_never_crash() {
  // A full beacon cut at every possible length, then random junk. With the
  // sanitizer build (CI) any read past the captured bytes fails the test.
  frames::beacon(fb, kAp, "Truncate-Me", 6, {2, 8});
  const sniffer::Frame full = fb.frame();
  sniffer::Frame f;
  for (uint16_t n = 24; n <= full.captured; ++n) {
    memcpy(&f, &full, sizeof(f));
    memset(f.data + n, 0xEE, sizeof(f.data) - n);  // garbage past the end
    f.captured = f.length = n;
    feed(f);
  }
  uint32_t seed = 12345;
  for (int i = 0; i < 3000; ++i) {
    memset(&f, 0, sizeof(f));
    for (auto& b : f.data) b = static_cast<uint8_t>((seed = seed * 1103515245u + 12345u) >> 16);
    f.kind = static_cast<sniffer::Kind>(seed % 3);
    f.subtype = (seed >> 3) % 16;
    f.captured = f.length = 24 + (seed >> 5) % (sniffer::kCaptureMax - 24);
    f.ms = millis();
    feed(f);
  }
  TEST_PASS();
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_beacon_inspector_reads_every_field);
  RUN_TEST(test_security_labels);
  RUN_TEST(test_non_utf8_names_become_safe_text);
  RUN_TEST(test_security_wpa3_only_is_not_labelled_wpa2);
  RUN_TEST(test_security_owe_only_is_not_labelled_wpa2);
  RUN_TEST(test_pmf_required);
  RUN_TEST(test_unknown_or_bad_bssid_is_an_error);
  RUN_TEST(test_own_hotspot_frames_are_ignored);
  RUN_TEST(test_hidden_network_revealed_by_probe_response);
  RUN_TEST(test_hidden_network_revealed_by_association);
  RUN_TEST(test_zero_filled_name_counts_as_hidden);
  RUN_TEST(test_probe_sniffer_keeps_four_names_and_counts_wildcards);
  RUN_TEST(test_data_frames_link_clients_to_their_network);
  RUN_TEST(test_broadcast_and_mesh_data_frames_are_ignored);
  RUN_TEST(test_hunt_channel_lookup);
  RUN_TEST(test_list_since_returns_only_changes);
  RUN_TEST(test_ap_table_full_replaces_least_recent);
  RUN_TEST(test_list_is_paged);
  RUN_TEST(test_clear_forgets_everything);
  RUN_TEST(test_truncated_and_random_frames_never_crash);
  return UNITY_END();
}
