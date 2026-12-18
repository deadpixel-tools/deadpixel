# Testing DeadPixel

How we check that every feature from Stage 0 to Stage 6 still works, and
that DeadPixel stays passive. Five layers, from fast and automatic to slow
and human. Each automatic layer is **one command** and ends with a PASS/FAIL
summary.

| # | Layer | What it proves | Command (PowerShell, repo folder) | Board? | Time |
|---|-------|----------------|-----------------------------------|--------|------|
| 1 | Guardrails | The rules in `CLAUDE.md` hold in the source: nothing transmits, scans are passive, UI is self-hosted, every ⓘ has text | `.\tools\test.ps1 guardrails` | no | 2 s |
| 2 | Host unit tests | The pure logic (detectors, thresholds, frame + advert parsers) does exactly what the Decisions say, to the millisecond | `.\tools\test.ps1 unit` (runs in CI on every push) | no | 1 min |
| 3 | On-device unit tests | The real chip: flash layout, phone UI files on LittleFS, NVS, parser on Xtensa, BLE built listen-only | `.\tools\test.ps1 device -Port COM12` | USB | 2 min |
| 4 | Black-box API test | The whole running firmware, through the same JSON commands the phone sends, on demo mode's scripted world | `.\tools\test.ps1 blackbox -Port COM12` | USB or hotspot | 6 min (`-Quick`: 2 min) |
| 5 | Manual checklist | What only a person with a phone can judge: looks, touch, buzz, walking around | the list at the end of this page | phone | 20 min |

Run everything automatic in one go: `.\tools\test.ps1 all -Port COM12`.

`tools\test.ps1` uses PlatformIO's own Python and `pio`, so nothing has to be
on your PATH. Each layer can also be run directly; the raw commands are in
each section below.

## Why layers?

A bug is cheapest to find in the fastest layer that can see it. A wrong
deauth threshold shows up in layer 2 in a second, with the exact frame that
tipped it; on the real board you'd need an attacker and a stopwatch. But
layer 2 runs on your PC with fake hardware, so it can't tell you the UI
files made it into flash (layer 3), or that the web server, bus, sniffer and
detectors work together on the real chip (layer 4), or that the buzz feels
right on a phone (layer 5).

---

## 1. Guardrails: `tools/guardrails.py`

```powershell
python tools/guardrails.py
```

Reads the source; needs no board and no compiler. Runs in CI on every push.
Checks:

| Check | Fails when |
|-------|-----------|
| No transmit / advertise / connect APIs in `src/` | any of `esp_wifi_80211_tx`, `esp_wifi_internal_tx`, `WIFI_SCAN_TYPE_ACTIVE`, NimBLE advertising / client / server, `setActiveScan(true)`, classic BT inquiry appears in code (comments are ignored) |
| WiFi scan is passive unless the user opts in | `wifi.scan` stops defaulting to `passive = true`, or `WiFi.scanNetworks` stops getting that flag |
| Sniffer hops use passive scan passes | the sniffer's `scan_type` is anything but `WIFI_SCAN_TYPE_PASSIVE` |
| BLE passive, NimBLE observer-only | `setActiveScan(false)` is gone, or a `-DCONFIG_BT_NIMBLE_ROLE_*_DISABLED` flag left `platformio.ini` |
| Out-of-scope commands stay reserved | a name in `bus.cpp`'s `kOutOfScope` disappears or gets registered, or any command name looks like an attack (`deauth`, `jam`, `evil`, `pmkid`...) |
| Phone UI is self-hosted | `data/` loads a script, stylesheet, image, font or `fetch()` from another host |
| LittleFS names fit | a file in `data/` has a name over 31 characters |
| Every ⓘ key exists | the UI asks `learn.json` for a key it doesn't have |
| Every alert / BLE kind is explained | a `monitor` alert kind has no `find_<kind>`, or a BLE kind no `ble_kind_<kind>` |
| Demo addresses are made up | `demo.cpp` stops forcing "locally administered" addresses |
| SPDX headers | a source, test or tool file has no licence line |
| CLAUDE.md guardrails | the passive-only rules vanish from `CLAUDE.md` |
| No personal e-mail | a tracked file contains an e-mail that isn't a noreply address (the address itself is never printed) |

## 2. Host unit tests: `pio test -e native`

```powershell
pio test -e native
```

Compiles the real firmware sources (`monitor.cpp`, `devices.cpp`,
`trusted.cpp`, `ble_adv.cpp`) into a PC program, with small fakes for the
hardware in `test/support/`:

- `Arduino.h`, `WiFi.h`, `Preferences.h`: just enough Arduino for the logic.
  `millis()` is a clock the test moves by hand.
- `fakes.cpp`: the command bus records every command and event, so a test
  calls `monitor.alerts` exactly as the phone would; the sniffer fake hands
  frames straight to the tools; NVS is an in-memory map.
- `frames.h`: builds 802.11 frames byte by byte (like demo mode does).

| Suite | Tests | Covers |
|-------|-------|--------|
| `common/test_ble_adv` (also runs on the board) | 17 | AD structures, names (UTF-8-safe cut), UUIDs, manufacturer data, malformed adverts, Find My / DULT / Find Hub / SmartTag / Tile trackers and their separated state, iBeacon, Eddystone, Apple, Fast Pair, Microsoft, address types |
| `native/test_detectors` | 39 | Deauth: 6 in 1 s, 12 in 15 s, the 11-per-window edge, disassoc, own hotspot, targeted vs broadcast, one ongoing alert, new alert after 2 quiet min, 40 frames across 4+ forged networks. Karma: 3 names in 60 s and the edges. Hotspot clone (both ways). Evil twin: open / WEP copies, OWE transition, stale partners, only while listening. Rogue AP: other maker = warn, same maker = info. Trusted list in NVS and in demo. Alerts: newest first, ack + LED, dismiss stays hidden while the attack goes on, clear, 20-alert limit, tracker alerts, `monitor.test` labels. Monitor mode: resume after 2 s, start/stop ownership, power-up setting, thresholds in status |
| `common/test_web_guard` (also runs on the board) | 4 | Raw `/d/` files never served (also `//d`, `/./d`, `..`); only DeadPixel's own page: `Host` must be the hotspot IP or `deadpixel.local` (`:80`, case, trailing dot ok; look-alike names refused); `/ws` `Origin` must be `http://` + one of those (`https`, `null`, paths refused; missing allowed); page token compared exactly |
| `common/test_lockout` (also runs on the board) | 5 | Locked board (default hotspot password): a phone may only run `hello`, `ping`, `hotspot.status`, `hotspot.setpass`; serial and the CYD screen stay trusted; `/x/` and `/d/` refused (also via `//d`, `/./d`, `..`); only telemetry events pass |
| `native/test_config` | 10 | Hotspot password: new board uses the default `deadpixel`, own password saved and kept, reset, refused passwords (too short/long, the default, control characters, non-ASCII) change nothing, 8 and 63 character edges, the old random password is kept (never over the user's own; an unusable one is dropped), locked follows the password the hotspot runs on (saved-but-not-restarted stays locked), a damaged entry falls back to the default |
| `native/test_devices` | 18 | Beacon inspector (SSID, channel, country, rates, 802.11n/ax, PMF, WPS, interval), security labels incl. WPA3-only and OWE, hidden SSID reveal by probe response and by association, probe sniffer (4 names, wildcards), client map, Hunt channel lookup, `since`, table full, clear, every truncation of a beacon + 3,000 random frames |

In CI the tests are built with AddressSanitizer + UBSan (`DP_SANITIZE=1`,
see `test/support/sanitize.py`), so a parser that reads one byte past a
frame fails instead of passing by luck.

### Host unit tests on Windows

They need a C++ compiler for the PC, which a PlatformIO install doesn't
include (it only has the ESP32 cross-compiler). CI runs them on every push
anyway, so this is optional. If you want them locally:

1. `winget install -e --id MSYS2.MSYS2`
2. In the "MSYS2 UCRT64" terminal: `pacman -S mingw-w64-ucrt-x86_64-gcc`
3. Add `C:\msys64\ucrt64\bin` to your PATH, open a new terminal, and
   `.\tools\test.ps1 unit` stops saying SKIP.

## 3. On-device unit tests: `pio test -e devicetest`

```powershell
pio test -e devicetest --upload-port COM12 --test-port COM12
pio run -e headless -t upload --upload-port COM12   # put DeadPixel back
```

PlatformIO builds a small test program, flashes it **in place of DeadPixel**,
and reads Unity's results over the serial port. `tools\test.ps1 device`
re-flashes DeadPixel for you afterwards. LittleFS (the phone UI) and your
saved settings (hotspot password, nicknames, trusted networks) are not
touched; the NVS test uses its own scratch namespace, `dp_selftest`. The
radio is never switched on.

| Suite | Covers |
|-------|--------|
| `common/test_ble_adv` | the same 17 parser tests, on the real Xtensa chip |
| `device/test_platform` | 4 MB flash; partitions exactly as `partitions.csv` (NVS at 0x9000, 2.25 MB app, LittleFS at 0x250000); LittleFS mounts without formatting; all 12 UI files present; every name ≤ 31 characters; `learn.json` parses and covers all 6 alert kinds; `oui.bin` full size; NVS round trip; hardware RNG varies; demo-style addresses always locally administered; NimBLE roles compiled out; free heap before the radio starts |

If the port isn't found, check the Silicon Labs CP210x driver (Device
Manager should list "Silicon Labs CP210x USB to UART Bridge (COM12)"), and
close any open serial monitor first.

## 4. Black-box API test: `tools/blackbox.py`

```powershell
# over USB (no WiFi needed):
%USERPROFILE%\.platformio\penv\Scripts\python.exe tools\blackbox.py --serial COM12
# over the hotspot (join DeadPixel-XXXX first); adds web page + telemetry checks:
python tools\blackbox.py --ws 192.168.4.1
```

Talks to the running firmware the way the phone does (same JSON commands and
events; over USB it uses the serial console). It switches **demo mode** on,
which makes the run repeatable: the radio only runs the hotspot, every
network and device is invented, and the scripted attacks happen on a fixed
timeline counted from when listening starts. Nothing is transmitted at any
point, including the "active scan" check (demo mode never scans). At the end
it puts the board back as it found it.

| Section | Checks |
|---------|--------|
| Stage 0-1 | `hello` facts, all 40 commands registered, the 7 attack commands refused as "passive-only", clear errors (unknown command, bad JSON, bad params), `ping`, `sys.info`; over WiFi also telemetry every 2 s and the web pages (and 404) |
| Demo mode | fresh world with clock 0, real board MAC hidden, lists cleared when switching |
| Stage 2 | `wifi.scan` defaults to passive, refuses a second scan, results + 13-channel occupancy, hidden network listed; active scan only when asked |
| Stage 3 | sniffer sweep with live `sniff.stats`; BLE start (demo) reports passive |
| Stage 4a | all 10 named networks; security + channel per network; beacon inspector (PMF, WPS, 802.11 modes, interval); client map; probed names; `since` filter |
| Stage 4b | nicknames (trim, 24-character cut, remove, event); Hunt refuses bad/unknown targets, then parks on ch 6 with ~4 readings a second and restores the sweep |
| Stage 5 | monitor mode keeps listening and refuses `sniff.stop`; the scene timeline below; ack, dismiss, the 5 `monitor.test` demo alerts (labelled, with explain keys), clear, thresholds; free heap with everything running |
| Stage 6 | BLE device kinds, separated Find My tracker, address types, 2-minute demo tracker alert |

The demo timeline it waits for (seconds of listening, `demo.cpp`):

| When | Scene | Expected alert |
|------|-------|----------------|
| 25 s | hidden network answers a probe | "Backstage" revealed (probe response) |
| 40-130 s | open copy of "Neon Arcade" | `evil_twin`, high |
| 75-80 s | deauth flood on "Pixel Cafe" | `deauth_flood`, high, broadcast |
| ~140 s after BLE start | separated Find My tag stays near | `tracker`, warn |
| 150-240 s | untrusted radio named "Lab-Net" | `rogue_ap`, warn |
| 265-271 s | one radio answers as 3 names | `karma`, high |

`--quick` stops after the deauth scene. `--report file.md` writes the
results as a Markdown table (`tools\test.ps1` writes `blackbox-report.md`,
which git ignores).

Privacy: older firmware printed the hotspot password in the boot log (current
firmware never logs it). The script only reads response (`<< `) and event (`<* `) lines and never prints
raw serial output.

## 5. Manual checklist (phone)

Do this on the phone after any UI change, and before a release. Tick as you
go; anything that fails is a bug report with a screenshot.

**Connect and install (Stage 1)**
- [ ] Join `DeadPixel-XXXX`; the UI loads at `http://192.168.4.1` with the logo, Orbitron headings and the animated loader. No internet needed (switch mobile data off to be sure).
- [ ] Add to home screen; it opens full-screen with the DeadPixel icon.
- [ ] Badge shows LINKED; walk out of range or restart the board: RECONNECTING, then LINKED again by itself.
- [ ] Hotspot password: a freshly flashed board joins with `deadpixel` and the page shows only "Set your own password" (no tabs usable, also in demo mode); http://192.168.4.1/x/history.json answers 403. A 7-character password or two that don't match are refused; a good one restarts the board and the phone must rejoin with it; then every tab works and the log never shows the password. Hold BOOT 5 s: the LED blinks fast from 1 s, the board restarts on `deadpixel`, locked again.
- [ ] Live log scrolls; telemetry (uptime, heap, phones) updates every couple of seconds.
- [ ] Each theme (Synthwave, Terminal, Outrun) is readable; tabs switch; sections collapse.
- [ ] The status LED: heartbeat when idle, fast blink while listening, double flash on an alert.

**Scan and listen (Stages 2-3)**
- [ ] Passive scan lists real networks; the passive/active note is clear; active scan needs a deliberate switch.
- [ ] Packet monitor sweep: rates and channel bars move; the phone stays connected for 5 minutes of sweeping.

**Devices (Stage 4)**
- [ ] Device list fills; signal bars + words (Weak/Fair/Good/Strong) match how close things are.
- [ ] Search, sort and filter behave; a nickname set on one phone shows on a second phone.
- [ ] Beacon inspector opens from a network; every ⓘ opens a sheet with text (spot-check 10).
- [ ] Hunt mode: pick your own router, walk away and back: the meter goes colder then warmer.

**Alerts (Stage 5)**
- [ ] Settings → demo alerts: each of the 5 shows a banner, badge count, the explain-this-finding card, and says DEMO.
- [ ] Buzz on Android; beep when switched on; both remembered after reload.
- [ ] Dismiss an alert: it stays gone; Clear all: list empty, badge 0.
- [ ] Monitor mode on, start on power-up on, unplug and replug with no phone: after reconnecting the phone, monitor is armed and listening.
- [ ] *Authorized only, your own gear:* a real deauth test against your own router alerts within a few seconds (tested 2026-12-03).

**Demo mode**
- [ ] Switching demo on reloads the page; DEMO badge shows; no real network names anywhere (log included); switching off reloads again and real lists are back.

**Bluetooth (Stage 6)**
- [ ] BLE tab: start shows nearby phones/earbuds with sensible kinds; the passive note is visible.
- [ ] *Optional:* an AirTag left away from its owner's phone, carried with you for 10+ minutes, raises "Tracker travelling with you".

---

## CI

`.github/workflows/build.yml` runs on every push to `main` and every PR:

- `pio run -e headless`, `pio run -e cyd28` (both boards must compile)
- `guardrail checks` (layer 1)
- `pio test -e native` (layer 2, with sanitizers)
- `static analysis (cppcheck)`: `tools/static_check.py` reads `src/` for
  all three boards and fails on cppcheck "error" findings (leaks,
  out-of-bounds, use after scope); warnings and style are printed as advice.
  Run it locally: `pip install cppcheck==1.5.3`, then
  `python tools/static_check.py`. Suppressions and reasons are at the top of
  the script. (`pio check` isn't used: its bundled cppcheck 2.11 can't expand
  ArduinoJson's macros and silently skipped most files.)

Layers 3-5 need the board or a phone, so they are run by hand before a
merge that touches firmware behaviour: `.\tools\test.ps1 all -Port COM12`.

## Adding tests

- New pure logic (a detector, a parser): add a `void test_...()` to the
  matching file in `test/native/` (or a new `test/native/test_xxx/` folder),
  call it in `RUN_TEST(...)` at the bottom. Include the `.cpp` under test at
  the top, the way the existing suites do.
- Something that needs the chip: `test/device/`.
- A new command or event: add it to `EXPECTED_COMMANDS` in
  `tools/blackbox.py` and a `run.check(...)` for what it should do.
- A new rule: a `@check(...)` function in `tools/guardrails.py`.
- A new phone-only behaviour: a line in the manual checklist above.

## Results log

Newest first. Failures are bugs to fix in a separate change, not in the tests.

### 2026-12-03: after the fixes

The 3 bugs below are fixed. `parseRsn` claims WPA2 only for a WPA2-era AKM,
and `monitor.test` keeps the DEMO label on every note update. Results are
below.

### 2026-12-03: first full run

Firmware at the Stage 6 merge, ESP32 DevKit on USB, the native tests in CI.

| Layer | Result |
|---|---|
| 1. Guardrails | 13/13 PASS (here and in CI) |
| 2. Host unit tests (CI) | 72/76 PASS, 4 FAIL |
| 3. On-device tests | 29/29 PASS |
| 4. Black-box, serial, full timeline | 35 PASS, 1 FAIL, 2 SKIP (telemetry and HTTP need `--ws`) |

The failures come from three bugs:

1. **Every RSN element is labelled WPA2.** `parseRsn` in `devices.cpp` sets
   WPA2 for any RSN element before it looks at the key-management suites.
   As a result:
   - A WPA3-only network shows as "WPA2/3" (`test_security_wpa3_only_is_not_labelled_wpa2`).
     The black-box run sees the same thing on the demo network "Grid Office".
   - An OWE-only network shows as WPA2 (`test_security_owe_only_is_not_labelled_wpa2`).
2. **False evil-twin alert for OWE transition mode.** This one follows from
   bug 1. The open half and the OWE half of one network look like two
   different security types, so the pair is flagged as a twin
   (`test_owe_transition_pair_is_not_a_twin`).
3. **The demo deauth alert loses its "DEMO, not real" label.** In
   `monitor.test`, frames 7 to 12 of the made-up deauth flood replace the
   alert's note, so the stored alert loses the label. The first event still
   carries it (`test_monitor_test_raises_labelled_demo_alerts`).

CI marks a native suite `[ERRORED]` when it has failures: the program gets
SIGINT after Unity prints its results. Every test result still prints, so read
the PASS and FAIL lines rather than the suite label.
