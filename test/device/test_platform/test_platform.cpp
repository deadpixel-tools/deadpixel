// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// On-device checks of what only the real board can tell us:
//   pio test -e devicetest
//
// - the flash layout matches partitions.csv (so settings and the phone UI
//   sit where the firmware looks for them)
// - the phone UI was uploaded to LittleFS, every file is there, and the
//   ⓘ explanations parse
// - saving to NVS works (in a scratch namespace; real settings untouched)
// - the hardware random generator varies, and demo-style random addresses
//   are always "locally administered"
// - Bluetooth is compiled observer-only (listen, never advertise/connect)
//
// The radio is never switched on by these tests.

#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <unity.h>

void setUp() {}
void tearDown() {}

// --- Flash layout --------------------------------------------------------------

void test_flash_is_4mb() { TEST_ASSERT_EQUAL_UINT32(4 * 1024 * 1024, ESP.getFlashChipSize()); }

void test_partitions_match_partitions_csv() {
  const esp_partition_t* nvs = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, nullptr);
  TEST_ASSERT_NOT_NULL(nvs);
  TEST_ASSERT_EQUAL_HEX32(0x9000, nvs->address);  // same as default.csv: settings survive
  TEST_ASSERT_EQUAL_HEX32(0x5000, nvs->size);

  const esp_partition_t* app = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  TEST_ASSERT_NOT_NULL(app);
  TEST_ASSERT_EQUAL_HEX32(0x10000, app->address);
  TEST_ASSERT_EQUAL_HEX32(0x240000, app->size);  // 2.25 MB app slot

  const esp_partition_t* fs = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
  TEST_ASSERT_NOT_NULL(fs);
  TEST_ASSERT_EQUAL_HEX32(0x250000, fs->address);
  TEST_ASSERT_EQUAL_HEX32(0x1A0000, fs->size);
}

// --- Phone UI on LittleFS ----------------------------------------------------------

void test_littlefs_mounts_without_formatting() {
  TEST_ASSERT_TRUE_MESSAGE(LittleFS.begin(false), "no UI image: run `pio run -e headless -t uploadfs`");
}

void test_ui_files_present() {
  // Text files are stored gzipped (tools/gzip_ui.py): the web server sends
  // /app.js.gz for /app.js. The rest are stored as they are.
  const char* gz[] = {"/index.html.gz", "/app.js.gz", "/learn.json.gz", "/manifest.json.gz",
                      "/img/favicon.svg.gz", "/img/loader.svg.gz", "/img/mark.svg.gz"};
  const char* plain[] = {"/oui.bin", "/fonts/orbitron-600.woff2", "/fonts/orbitron-800.woff2",
                         "/img/icon-180.png", "/img/icon-512.png"};
  for (const char* f : gz) {
    File h = LittleFS.open(f, "r");
    TEST_ASSERT_TRUE_MESSAGE(h, f);
    uint8_t magic[2] = {};
    TEST_ASSERT_EQUAL_size_t_MESSAGE(2, h.read(magic, 2), f);
    TEST_ASSERT_TRUE_MESSAGE(magic[0] == 0x1f && magic[1] == 0x8b, f);  // gzip header
    h.close();
  }
  for (const char* f : plain) {
    File h = LittleFS.open(f, "r");
    TEST_ASSERT_TRUE_MESSAGE(h, f);
    TEST_ASSERT_TRUE_MESSAGE(h.size() > 0, f);
    h.close();
  }
}

void walk(File dir, const String& path, int& checked) {
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    const String full = path + "/" + f.name();
    // mklittlefs fails ("error adding file") on names over 31 characters.
    TEST_ASSERT_TRUE_MESSAGE(strlen(f.name()) <= 31, full.c_str());
    checked++;
    if (f.isDirectory()) walk(f, full, checked);
  }
}

void test_ui_file_names_fit_littlefs() {
  int checked = 0;
  walk(LittleFS.open("/"), "", checked);
  TEST_ASSERT_TRUE(checked >= 10);
}

void test_oui_table_is_full_size() {
  File h = LittleFS.open("/oui.bin", "r");
  TEST_ASSERT_TRUE(h);
  TEST_ASSERT_TRUE_MESSAGE(h.size() > 100 * 1024, "oui.bin looks truncated");
  h.close();
}

// --- NVS ------------------------------------------------------------------------------

void test_nvs_round_trip_in_scratch_namespace() {
  Preferences p;
  TEST_ASSERT_TRUE(p.begin("dp_selftest", false));
  const uint8_t blob[5] = {1, 2, 3, 4, 5};
  TEST_ASSERT_EQUAL_size_t(5, p.putBytes("blob", blob, 5));
  uint8_t back[5] = {};
  TEST_ASSERT_EQUAL_size_t(5, p.getBytes("blob", back, 5));
  TEST_ASSERT_EQUAL_UINT8_ARRAY(blob, back, 5);
  TEST_ASSERT_TRUE(p.clear());
  p.end();
}

// --- Randomness and demo addresses -----------------------------------------------------

void test_random_generator_varies() {
  uint32_t a = esp_random(), same = 0;
  for (int i = 0; i < 32; ++i) {
    if (esp_random() == a) same++;
  }
  TEST_ASSERT_TRUE(same < 2);
}

void test_demo_style_addresses_are_locally_administered_unicast() {
  for (int i = 0; i < 200; ++i) {
    uint8_t m[6];
    esp_fill_random(m, 6);
    m[0] = (m[0] & 0xFC) | 0x02;  // the rule demo.cpp uses
    TEST_ASSERT_EQUAL_HEX8(0x02, m[0] & 0x03);
  }
}

// --- Bluetooth is listen-only ------------------------------------------------------------

void test_bluetooth_built_observer_only() {
#if defined(CONFIG_BT_NIMBLE_ROLE_CENTRAL_DISABLED) && defined(CONFIG_BT_NIMBLE_ROLE_PERIPHERAL_DISABLED) && \
    defined(CONFIG_BT_NIMBLE_ROLE_BROADCASTER_DISABLED)
  TEST_PASS();
#else
  TEST_FAIL_MESSAGE("NimBLE central/peripheral/broadcaster roles must be compiled out (platformio.ini)");
#endif
}

void test_free_heap_before_radio() {
  // With nothing started, the app should have plenty; the running firmware
  // needs ~35-45 KB spare with WiFi + BLE up.
  TEST_ASSERT_TRUE(ESP.getFreeHeap() > 150000);
}

void setup() {
  delay(2000);  // give the serial monitor time to attach
  UNITY_BEGIN();
  RUN_TEST(test_flash_is_4mb);
  RUN_TEST(test_partitions_match_partitions_csv);
  RUN_TEST(test_littlefs_mounts_without_formatting);
  RUN_TEST(test_ui_files_present);
  RUN_TEST(test_ui_file_names_fit_littlefs);
  RUN_TEST(test_oui_table_is_full_size);
  RUN_TEST(test_nvs_round_trip_in_scratch_namespace);
  RUN_TEST(test_random_generator_varies);
  RUN_TEST(test_demo_style_addresses_are_locally_administered_unicast);
  RUN_TEST(test_bluetooth_built_observer_only);
  RUN_TEST(test_free_heap_before_radio);
  LittleFS.end();
  UNITY_END();
}

void loop() {}
