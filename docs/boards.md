# DeadPixel boards and feature tiers

Status: **approved** 2026-12-03 (the S3 is a bonus for v1.0, not a promise). Step 2 (board profiles for the two Base boards, `caps` in `hello`/`sys.info`) built 2026-12-05; the Plus and Dual-band boards are still planning only.
See "When to build it" at the end for how this fits around Stage 7.

## The idea in plain words

DeadPixel should run on more than one kind of ESP32 board, and a better
board should unlock more features. Every board runs the **same
codebase** and the **same phone UI**. The firmware asks "what can this
board do?" when it starts, and the phone shows only what that board
supports.

Two rules keep this from getting messy:

1. **The cheap boards are never second-class.** Everything in v1.0 runs
   on the plain ESP32 DevKit and the 2.8" CYD. A better board gives you
   *more* (longer history, bigger lists, 5 GHz), never the *only* way to
   use a core feature.
2. **Passive on every board.** A stronger chip means DeadPixel can
   *listen* to more, never that it transmits more. The guardrails in
   `CLAUDE.md` (no deauth, no evil twin, no handshake capture, active
   scanning opt-in only) are identical on every tier, and
   `tools/guardrails.py` checks every board's code the same way.

## Why tiers, and why RAM decides them

The architecture review (`docs/architecture-review.md`) found that
**RAM** is what limits DeadPixel today, not flash or CPU speed. With the
WiFi sniffer and Bluetooth both listening, the ESP32-WROOM-32 has about
40 KB of working memory left. Every future feature (joining a network,
history, the touchscreen) needs some of that.

Some newer boards add **PSRAM**: an extra memory chip of 2 to 8 MB next
to the processor. It is slower than built-in RAM, so it is not used for
the radio itself, but it is perfect for big lists, history and capture
buffers. That is the main thing that separates the tiers.

## The tiers

| Tier | Boards | Chip | Memory | Radios | Status |
|---|---|---|---|---|---|
| **Base** | ESP32-WROOM-32 DevKit (headless), 2.8" CYD (ESP32-2432S028) | ESP32 (classic, 2 cores) | ~320 KB usable RAM, no PSRAM, 4 MB flash | WiFi 2.4 GHz, Bluetooth LE **and Classic** | Today's targets. The v1.0 promise. |
| **Plus** | ESP32-S3 DevKit with PSRAM (e.g. ESP32-S3-DevKitC-1 N16R8: 16 MB flash, 8 MB PSRAM); later S3 screen boards | ESP32-S3 (2 cores) | ~512 KB RAM **+ 8 MB PSRAM**, 8-16 MB flash | WiFi 2.4 GHz, Bluetooth LE 5 (no Classic) | First new target. |
| **Dual-band** (experimental) | ESP32-C5 DevKit; NM-CYD-C5 style screen boards | ESP32-C5 (1 core, RISC-V) | ~384 KB RAM, PSRAM on some modules | WiFi **2.4 + 5 GHz** (WiFi 6), Bluetooth LE 5, 802.15.4 | After v1.0. Young chip, see risks below. |

**Not planned as targets, noted for later:**

- **ESP32-WROVER** (classic ESP32 + PSRAM). Same chip as Base, so it
  could be a cheap "Base with more memory" later. Low effort once the
  board profile exists, but not worth buying hardware for now.
- **ESP32-C6.** WiFi 6 but 2.4 GHz only, so it adds little over Base for
  WiFi. Its 802.15.4 radio could listen to Zigbee/Thread (smart-home)
  traffic one day, which the C5 can do too. Revisit only if that feature
  becomes a goal.
- **ESP32-S2 / C3.** No advantage over Base (the S2 has no Bluetooth at
  all). Skipped.

### What each tier gets

"Base" features run on every tier. Rows marked Plus or Dual-band are
the extras a better board unlocks.

| Feature | Base | Plus (S3 + PSRAM) | Dual-band (C5) |
|---|---|---|---|
| Everything in v1.0 (Stages 0-11: WiFi passive suite, monitor mode + detectors, BLE scan + trackers, LAN discovery, history + export, phone UI) | ✅ | ✅ | ✅ (once ported) |
| Device / network list size | 64 APs, 128 clients, 64 BLE (today) | ~1,000+ of each | ~256 of each (more with PSRAM) |
| History (Stage 8) | Short session log in flash | Long sessions kept in PSRAM, saved in batches (gentler on flash) | Like Base, more with PSRAM |
| On-board capture buffer (PCAP export, packet anatomy) | Small (a few hundred frames) | Large (tens of thousands of frames) | Medium |
| Busy places (stadium, conference) | Pages and drops the quietest devices | Keeps everyone | Keeps more |
| Classic Bluetooth discovery (Stage 6b, opt-in) | ✅ **only here** (the S3 and C5 have no Classic Bluetooth) | ❌ | ❌ |
| Bluetooth LE 5 extras (long-range "Coded" and extended advertisements, listen-only) | ❌ (chip is LE 4.2) | ✅ | ✅ |
| 5 GHz WiFi: passive scan, sniffing, detectors (deauth flood, evil twin, rogue AP on 5 GHz) | ❌ | ❌ | ✅ |
| WiFi 6 details in the beacon inspector | Reads them from beacons | Reads them from beacons | Reads them + hears WiFi 6 frames |
| Native USB (no CP2102 driver needed on Windows) | ❌ | ✅ | ✅ |
| Bigger screens (3.5"+, Stage 9 UI scaled up) | 2.8" CYD | S3 screen boards | NM-CYD-C5 style |
| Network Check-up Part B (opt-in) | ✅ (smaller device list) | ✅ (larger device list) | ✅ |

Detail to settle when each tier is built: the exact list sizes, and
whether demo mode's synthetic world grows on bigger boards (it should,
so screen recordings look busy on a Plus board).

## How the code handles it: board profiles + capabilities

Today `src/hal/board.h` already keeps all board differences in one file,
and the rest of the code asks it questions ("which pin is the LED?").
This design keeps that idea and extends it in three steps.

### 1. One profile per board

Each board gets a small header, `src/hal/boards/<name>.h`, included by
`board.h` based on the build flag. It answers two kinds of question:

- **Capabilities**, as `constexpr bool` flags: `kHasScreen`,
  `kHasPsram`, `kHasClassicBt`, `kHasBle5`, `kHas5GHz`, `kHas802154`,
  `kHasNativeUsb`.
- **Sizes**, as numbers the rest of the code uses instead of hard-coded
  constants: `kMaxAps`, `kMaxClients`, `kMaxBle`, `kFrameQueueBytes`,
  `kCaptureFrames`, `kHistoryKB`.

Why `constexpr` instead of `#ifdef` everywhere: the compiler still
removes the unused code (a `kHas5GHz` branch on a Base board costs
nothing), but the code stays readable, and both branches are always
type-checked, so a Base build can't quietly break the Plus code.

Rule: **feature code checks a capability, never a board name.** The
5 GHz code asks `board::kHas5GHz`, not "is this a C5?". Then a future
board with 5 GHz gets the feature by setting one flag.

### 2. A runtime check for PSRAM

Some boards come in versions with and without PSRAM that look
identical. The profile says what the board *should* have; at boot the
firmware checks what is *actually* there (`psramFound()` and the
reported size) and picks list sizes to match. If PSRAM is missing it
falls back to Base sizes and logs a warning, instead of crashing.

Big tables move from fixed global arrays to buffers allocated once at
boot from PSRAM (when present) or normal RAM. The radio code (sniffer
callback, frame queue) stays in normal RAM on every board, because
PSRAM is too slow for code that runs inside the WiFi driver.

### 3. The phone asks the board what it can do

`hello` and `sys.info` gain a `caps` object, for example
`{"tier":"plus","psram_kb":8192,"5ghz":false,"classic_bt":false,
"max_clients":1024}`. The phone UI shows or hides controls from that
(no 5 GHz channel chips on a Base board, no Classic Bluetooth button on
a Plus board). One `app.js` for every board, so the phone UI never
forks. Each hidden feature still gets an ⓘ line in `learn.json`
("needs a dual-band board") so the learning layer explains the tiers.

### PlatformIO environments

Each board is one environment in `platformio.ini`, grouped by chip
family so shared settings live in one place:

```
[esp32]        ; classic ESP32 settings (today's [esp32] section)
[env:headless] ; extends esp32, -DBOARD_HEADLESS
[env:cyd28]    ; extends esp32, -DBOARD_CYD28

[esp32s3]      ; S3 settings: board, PSRAM flags, 16 MB partitions
[env:s3plus]   ; extends esp32s3, -DBOARD_S3PLUS

[esp32c5]      ; later: needs Arduino core 3 (see risks)
[env:c5dual]   ; extends esp32c5, -DBOARD_C5DUAL
```

Each chip family gets its own partition table (bigger app slot and
LittleFS on 16 MB boards). CI builds **every** environment on every
change, as it does today for the two Base boards, and the `native`
unit tests stay chip-independent. The website flasher gets one
`manifest.json` per environment and picks it from the chip it detects.

The CLAUDE.md rule "both environments must compile" becomes "**every**
environment must compile".

## Risks and costs (honest list)

- **More boards = more testing.** Each tier needs its own hardware on
  the desk and its own run of `docs/testing.md`. Recommendation: no more
  than one new tier at a time, and only once the previous one is
  stable.
- **Arduino core 3 for the C5.** DeadPixel builds on PlatformIO's
  `espressif32 @ 6.x`, which uses Arduino core 2. The ESP32-C5 (and C6)
  need Arduino core 3, which PlatformIO's official platform does not
  ship; the community `pioarduino` platform does. Moving to it touches
  every board (WiFi event names change, NimBLE-Arduino 1.4 → 2.x), so it
  is its own small project, done and tested on Base first. Note that
  NimBLE 2.x is also one of the review's options for Bluetooth heap
  churn (fix 7), so the two fit together.
- **The C5 is young.** Promiscuous mode on the C5 has open reports of
  mislabelled frame types in current ESP-IDF releases. Treat the
  Dual-band tier as experimental until our own tests pass on it.
- **5 GHz and the hotspot.** The ESP32 hotspot and the radio share one
  channel. Sweeping 5 GHz channels takes the radio further from the
  hotspot (on 2.4 GHz) than today's sweep, so phones may drop more often.
  The radio arbiter (review fix 4) is where this gets solved, which is
  one more reason it comes first.
- **Many 5 GHz channels are DFS (radar) channels.** That is fine for
  DeadPixel, because it only listens on them and never transmits.
- **The S3 has no Classic Bluetooth.** Stage 6b (Classic discovery)
  stays a Base-only feature. Worth saying plainly on the website, since
  it is the one place where the cheap board does more.

## When to build it

The board profile is groundwork; the new boards come later. In order:

1. **Review fixes 1 to 4 first** (page `devices.list`, reply size check,
   win back RAM, radio arbiter). They make Base stable, and Base is the
   v1.0 promise. The arbiter also needs to exist before 5 GHz.
2. **Board profile refactor, right after the fixes and before Stage 7**
   (effort: M, one or two evenings). Move today's `board.h` to the
   per-board profiles, turn the hard-coded list sizes into profile
   sizes, add `caps` to `hello`/`sys.info`. Still only the two Base
   boards, no behaviour change, so it is easy to verify: both envs
   compile, the test suite passes, the phone looks the same. Doing it
   now means Stage 7 and Stage 8 are written against capabilities from
   day one instead of being retrofitted.
3. **Stages 7 and 8 on Base**, as planned.
4. **Plus tier (ESP32-S3), after Stage 8**, because history and capture
   (Stage 8) are where PSRAM pays off most. Add `env:s3plus` to CI as
   soon as it compiles; turn on the bigger sizes and the PSRAM history.
   It is marked "experimental" until it passes the test plan. Plus-only
   features are **not** part of the v1.0 scope, so the Aug 2027 date
   doesn't move; if the S3 build is stable by then, it ships alongside
   v1.0 as a bonus target.
5. **Arduino core 3 migration, then the Dual-band tier (ESP32-C5), after
   v1.0** (1.1+), matching the roadmap's existing "extra board targets"
   item.

## Hardware to get (when the time comes)

- Plus: one ESP32-S3-DevKitC-1 **N16R8** (16 MB flash, 8 MB octal PSRAM),
  or a similar S3 board that says N16R8 or N8R8. The "R" number is the
  PSRAM size; boards without it give no benefit over Base.
- Dual-band: one ESP32-C5 DevKit, bought when step 5 starts (the boards
  are still changing).
