# DeadPixel firmware: architecture review

Reviewed: 2026-12-03, at `main` 8f6f21c (Stages 0 to 6 plus the test plan).
Method: read every source file, built both targets, and ran soak and
flood tests on the headless DevKit over its serial console (details in
"How it was tested" at the end).

## The short version (plain language)

The design is in good shape. The layers are clean, the passive-only
guardrails are solid and enforced by a script, and there is plenty of
**flash** left for Stages 7 to 11.

The problem is **RAM**, and the tests turned it into a real bug. With the
WiFi sniffer and Bluetooth both listening, the board has about 43 KB of
working memory free, and the biggest single piece is only about 25 KB.
When the phone asks for the Devices list, the board builds the whole
reply in memory at once. In a busy place that reply doesn't fit:

- With 64 networks around, the reply came out **cut short** (broken
  JSON), so the phone's Devices tab silently gets nothing. The more
  devices there were, the *shorter* the broken reply got.
- In a normal house, after about 7 minutes of real listening, building
  that reply used up so much memory that the Bluetooth stack couldn't get
  the few bytes it needed for the next advertisement, and **the whole
  board crashed and rebooted** (decoded from the crash record the board
  saved to flash).

The fix is the same one already used for the Bluetooth list: send the
Devices list in pages. Doing that, plus winning back roughly 20 to 25 KB
of RAM from a few oversized buffers, should come **before Stage 7**, because
joining a network (Stage 7), saving history (Stage 8) and the touchscreen
(Stage 9) all need memory too.

Second priority, also before Stage 7: one module should decide who uses
the radio at any moment. Today the sniffer, the WiFi scan, Hunt mode,
monitor mode and Bluetooth each take turns by convention. Joining a
network adds a user that can move the hotspot's channel, which this
"taking turns" approach doesn't handle.

## Scorecard

| Area | Grade | One line |
|---|---|---|
| Memory (RAM) | 🔴 Red | Unpaged Devices reply truncates, and starved the heap into a crash. ~43 KB free with sniffer + BLE. |
| Timing, tasks, radio sharing | 🟡 Amber | Works today; no single owner of the radio, no loop watchdog. |
| Robustness | 🔴 Red | One crash in ~2 hours of testing, triggered by an ordinary Devices refresh; root cause understood. Without that reply, 40 min with no crash, but the heap slowly fragments. |
| Modularity | 🟢 Green | Clean bus, transport-agnostic, detectors separate from radio. Small gaps for CYD and Stage 7. |
| Safety (passive guardrails) | 🟢 Green | Enforced in build flags and by `tools/guardrails.py`. Stage 7 needs two new rules (below). |
| Capacity, Stages 7 to 11 | 🟡 Amber | Flash: plenty. RAM: only after the fixes below. |

## Ranked fix list

**Progress:** fixes 3 and 4 done 2026-12-04 (branch `ram-and-radio`): the
sniffer's frame buffer is an 8 KB ring and the WebSocket queue is capped at
16, for about 8 KB more free memory with everything running (50.5 KB free,
largest block 31.7 KB, was 42.7 / 24.5 KB). The AsyncTCP stack is still
16 KB until it can be measured with a phone connected. The radio arbiter is
`src/core/radio.*`.

Fixes 1 and 2 are done (2026-12-03, merged as PR #13):
with full tables (64 APs + 128 clients) the list now arrives complete in 12
pages of at most 4.4 KB, and an oversized test reply gets a clean "reply
too large" error. Results are under "After fixes 1 and 2" at the end.

Effort: S = an hour or two, M = an evening, L = more.

1. **🔴 Page `devices.list` (M).** Same pattern as `ble.list`: up to 16
   entries per reply, the phone asks again with `{from: next}`. Also make
   `fillClient`/`fillApSummary` part of the paged loop. Change both
   `src/core/recon/devices.cpp` and the Devices tab in `data/app.js`.
   Fixes the broken list and removes the 20+ KB memory spikes that led to
   the crash.
2. **🔴 A size check before any big reply (S).** In `bus.cpp`, before
   serialising, compare `measureJson(doc)` with `ESP.getMaxAllocHeap()`
   and send a clear `"reply too large, try again"` error instead of a
   truncated one; `reserve()` the String up front so it doesn't double
   while growing. A safety net for every future command, not only
   devices.
3. **🟡 Win back RAM (S each, ~20 to 25 KB in total):**
   - The sniffer's frame queue holds 32 full 528-byte frames: **~17 KB,
     allocated at boot even when nothing is listening**
     (`sniffer.cpp`, `kQueueDepth` × `sizeof(Frame)`). Use an ESP-IDF byte
     ring buffer (`xRingbufferCreate`, variable-size items) of ~8 KB, so a
     32-byte data-frame header costs 32 bytes, not 528. Or create the queue
     on first `sniffer::start()`.
   - The AsyncTCP task gets a **16 KB stack** by default
     (`CONFIG_ASYNC_TCP_STACK_SIZE`). Measured peak use is in the stack
     table below; 8 KB (`-DCONFIG_ASYNC_TCP_STACK_SIZE=8192` in
     `platformio.ini`) would hand back 8 KB.
   - `WS_MAX_QUEUED_MESSAGES` defaults to 32 messages per phone. A phone
     that stops reading (screen off, radio away) can pin a lot of RAM.
     Set it to 8 to 12 via a build flag.
4. **🟡 A radio arbiter before Stage 7 (M).** One small module that owns
   the radio and grants it in order of priority: hotspot > station link
   (Stage 7) > Hunt > monitor/sniffer sweep > WiFi scan, with BLE's duty
   cycle as a setting. Today `monitor`, `hunt`, `wifi_scanner` and
   `sniffer` coordinate by calling each other, and the sniffer reads the
   hotspot channel once when it starts. On the ESP32 the hotspot and the
   station must share one channel, so **joining a network on another
   channel moves the hotspot**, and the phone may drop. The arbiter is the
   one place to handle that (and to stop sweeps while the station link is
   coming up).
5. **🟡 Keep the hotspot password out of the phone log (S).** `wifi_ap.cpp`
   logs it with `LOGI`, which also puts it in the 40-line ring that goes
   to phones (`hello`, the Log tab). It can show up in a screen recording
   outside demo mode, and in any log export in Stage 8. Print it to
   `Serial` only.
6. **🟡 Watchdog + "last crash" for a board out of sight (S).** The loop
   task isn't watched (only CPU 0's idle task is), so a hung `loop()` would
   sit there forever with the hotspot up. Call `enableLoopWDT()` in
   `setup()`. The firmware already saves a crash record to the
   `coredump` partition; report `esp_core_dump_image_check()` plus the
   reset reason in `sys.info` and on the phone ("restarted after a crash
   at 14:49"), so field crashes get noticed.
7. **🟡 Bluetooth heap churn (S to M).** With `setMaxResults(0)`,
   NimBLE-Arduino 1.4 still does `new NimBLEAdvertisedDevice` and a
   vector insert for **every** advertisement, then deletes it. That's
   hundreds of allocations per second in a busy room, which fragments
   the heap (largest free block stayed at about half of free memory), and
   any one failure aborts the board (it is where the crash happened).
   Options: give the BLE host a heap floor by fixing 1 to 3 first; later
   look at NimBLE-Arduino 2.x, which reworked scan results.
8. **🟢 Serve the phone UI gzipped (S).** `app.js` (74 KB), `index.html`
   (55 KB) and `learn.json` (43 KB) go over a radio that is only home part
   of the time. Gzipping at build time (`.gz` next to each file;
   ESPAsyncWebServer serves them automatically) cuts that to ~50 KB in
   total, speeds up page load, and frees ~120 KB of LittleFS for Stage 8.
9. **🟢 Small hardening (S).** `onFrame()` puts a 528-byte `Frame` on the
   WiFi driver's stack for every frame; use one static buffer instead
   (there is only one producer). `dplog::write()` prints to `Serial`
   outside its mutex, so lines from two tasks can interleave.

## Memory (🔴)

Measured on the DevKit (stress build, same code as `main` plus two
test-only commands):

| State | Free heap | Biggest free block |
|---|---|---|
| Booted, idle (hotspot + web server) | 76 KB | 47 KB |
| Sniffer sweeping + BLE + monitor mode | 42 to 44 KB | 22 to 25 KB |
| Same, lowest ever seen (`heap_min`) | **17.6 KB** | n/a |

Static RAM is 110 KB of 320 KB. The biggest fixed tables:

| Table | Size | Note |
|---|---|---|
| `devices::clients` (128) | 24.6 KB | 132 bytes of that per client are 4 probed names |
| sniffer frame queue (heap) | ~17 KB | see fix 3 |
| AsyncTCP task stack (heap) | 16 KB | see fix 3 |
| `ble::devices` (64) | 7.4 KB | |
| `devices::aps` (64) | 6.1 KB | |
| `dplog` ring (40 lines) | 6.1 KB | |
| `monitor::alerts` (20) | 3.9 KB | |
| NimBLE once started | ~31 KB | stays until reboot (by design) |

**The Devices reply, measured.** With demo mode and a test command that
fills the tables, then `devices.list {since: 0}`:

| Contents | What came back |
|---|---|
| 64 APs + 8 clients | 9,768 bytes, cut off mid-entry |
| 64 APs + 16 clients | 7,257 bytes, cut off |
| 64 APs + 32 clients | 3,413 bytes, cut off |
| 64 APs + 64 clients | 251 bytes, cut off |

The JSON document and the serialised String both live on the heap. The
more entries, the more the document takes, the less is left for the
String, so the reply gets shorter. ArduinoJson stops writing when the
String can't grow, so the result is invalid JSON; the phone's
`JSON.parse` fails and drops it silently (`app.js` line 80), and the
request times out. Over WiFi it is slightly worse than over serial,
because AsyncWebSocket makes one more copy for sending.

**The crash, decoded.** From the core dump in the `coredump` partition,
read with esptool and decoded against the firmware ELF:

```
NimBLEDevice::host_task -> ble_hs_hci_evt_le_adv_rpt -> NimBLEScan::handleGapEvent
  -> operator new -> (allocation fails) -> std::terminate -> abort()
```

So: the loop task was building a large Devices reply, the heap ran dry,
and at that moment the Bluetooth host tried to allocate its per-advert
object. Exceptions are off on this platform, so a failed `new` is an
instant reboot. **Any task's allocation can be the one that fails**,
which is why the fix is to keep the heap from running dry (fixes 1 to 3),
not to patch NimBLE.

## Timing, tasks and radio sharing (🟡)

- **Tasks.** `loop()` (core 1, 8 KB stack) runs every command and every
  tool; radio callbacks only copy into queues. That's the right shape:
  no command handler runs in parallel with another. Measured stack
  headroom is in the "Task stacks" table at the end.
- **Radio time.** The single 2.4 GHz radio is shared by: the hotspot
  (always), sniffer scan passes (≤ 400 ms away, 150 ms home), BLE (listens
  50 ms of every 100 ms through coexistence), and on-demand WiFi scans.
  During the soak, 14 of 14 WiFi scans while monitor mode was armed
  succeeded and the sweep resumed after each. Command round trips stayed
  under 250 ms. BLE's 50% window also halves what the sniffer hears, which
  is fine today but should be a setting under the arbiter (fix 4).
- **Not measured:** the WebSocket under real phone load. The test PC is
  wired and can't join the hotspot, so all tests used the serial console.
  A phone check with the Devices tab open in a busy place is the obvious
  next test after fix 1.

## Modularity (🟢)

What's good:
- `bus` is transport-agnostic: WebSocket and serial are both just sinks,
  which proves the CYD screen and a possible BLE transport can plug in the
  same way.
- Radio callbacks → queues → consumers in `loop()`. Detectors (`monitor`)
  and tools (`devices`, `packet_monitor`, `hunt`) are consumers of the
  sniffer and don't touch the radio's callback context.
- Pure logic (`ble_adv`, frame parsing, detectors) is unit-tested on the
  PC, and demo mode feeds the real code paths through `sniffer::inject` /
  `ble::inject`.

What to watch:
- **CYD screen (Stage 9).** Going through `bus::submit` means building
  JSON text and parsing it back inside the same chip. Fine for buttons;
  for drawing lists, read the tables directly through small read-only
  accessors (like `devices::forEachAp`, which already exists) and listen
  to events, so the screen doesn't add JSON memory spikes.
- **Radio users talk to each other directly** (see fix 4).
- **Demo mode is a hub**: `demo.cpp` reaches into devices, monitor, the
  WiFi scanner, names, trusted, BLE and Hunt. That's acceptable for now;
  if it grows, add one "world switched" event that modules subscribe to.
- **Storage** is split today: LittleFS for the UI (`hal/storage`), NVS
  for settings, names and trusted networks. Stage 8 needs one history
  store behind `hal/storage` that is LittleFS on the headless board and
  SD on the CYD.

## Safety: passive guardrails (🟢)

- NimBLE is built observer-only (central, peripheral and broadcaster
  compiled out), scans are passive, WiFi scans default to passive, sniffer
  passes are passive, the out-of-scope command names are reserved and
  refused (`bus.cpp`), and `tools/guardrails.py` checks all of this from
  source. Good.
- **New rules for Stage 7** (station mode), worth adding to CLAUDE.md and
  to `guardrails.py`:
  1. The mDNS responder (`MDNS.begin("deadpixel")` in `wifi_ap.cpp`)
     must answer on the **hotspot only**. If it also runs on the station
     interface, the board announces "deadpixel.local" to the network it
     joined, which is both transmitting and unwelcome on an engagement.
  2. Set a neutral DHCP hostname (not "deadpixel", not the default
     "esp32-XXXXXX") and document that joining a network necessarily
     sends association, DHCP and ARP frames. Passive LAN discovery should
     listen only (no mDNS/SSDP queries) unless the Network Check-up mode
     is on.

## Capacity for Stages 7 to 11 (🟡)

| Resource | Used now | Left | Stages 7 to 11 need |
|---|---|---|---|
| App flash (2.25 MB slot) | 1.18 MB (52%) | ~1.1 MB | TFT_eSPI + screen UI ~150 to 250 KB, LAN discovery small, GPS small. **Fits.** |
| LittleFS (1.6 MB) | ~0.8 MB (UI 0.18 MB + `oui.bin` 0.52 MB) | ~0.8 MB | Stage 8 history on the headless board; gzip (fix 8) adds ~0.12 MB. **Fits**, with a size cap. |
| NVS (20 KB) | settings, 64 names, 16 trusted | fine | Don't put history in NVS. |
| RAM (heap with sniffer + BLE) | ~43 KB free, 25 KB largest block | **too little** | Station mode + LAN listeners ~10 to 15 KB, export streaming buffers a few KB, CYD drawing a few KB. **Needs fixes 1 to 3 first.** |

Recommendations for Stage 8:
- **SD logging is not needed on the headless board** for 1.0: LittleFS has
  room for a capped history file. On the CYD, use the built-in SD slot
  behind the same `hal/storage` interface.
- Write history in batches (every 30 to 60 s, append-only, fixed-size
  records) to spare the flash and avoid long stalls in `loop()`.
- **Stream exports** (PCAP, Wigle CSV, JSON) straight from flash to the
  phone with a chunked HTTP response; never build an export in RAM.
- Build the findings report (HTML/PDF) **on the phone** from the JSON
  export, not on the board.
- Note for Stage 10: GPS on a UART is cheap; on the CYD the SD card, touch
  and display already use most free pins.

## How it was tested

- **Builds:** `headless` and `cyd28` both compile. Flash/RAM numbers above
  are from `pio run -e headless`; table sizes from `xtensa-esp32-elf-nm`.
- **Test-only hooks** (compiled out unless `-DDP_STRESS=1`, added in this
  branch): `demo.stress {aps, clients}` fills the device tables with
  worst-case made-up entries (demo mode only, nothing transmitted), and
  `sys.stacks` reports the lowest free stack of each task. Also added to
  every build: `heap_largest` (biggest free block) in `sys.info` and
  telemetry, so fragmentation is visible on the phone.
- **Soak 1 (90 min, serial):** real radio (sniffer sweep + BLE + monitor
  mode), polling `sys.info` every 10 s, `devices.list` / `ble.list` /
  `monitor.alerts` every 30 s, a passive WiFi scan every 5 min; then demo
  mode with full tables and bursts of 12 commands plus bad and oversized
  input. Result: one crash (above) after 7 minutes of real listening; the
  flood phase never got a complete Devices reply; bad JSON, an oversized
  line and a reserved attack command were all refused cleanly.
- **Soak 2 (40 min, serial):** same real-radio setup, but without asking
  for the Devices list. Result: **no crash, no timeouts**, 7 of 7 WiFi
  scans fine, BLE table full (64). Free heap drifted from 43 KB to about
  41.7 KB and settled, but the lowest point reached 23.8 KB and the
  biggest free block shrank from 24.5 KB to 16 to 20 KB: the heap is
  slowly fragmenting (fix 7), so the margin keeps getting thinner the
  longer the board runs.
- The soak script is `tools/soak.py` (pyserial, PlatformIO's Python). It
  only reads lines starting with `<< ` / `<* ` and crash markers, so the
  hotspot password in the boot log is never stored.

### Task stacks (lowest free stack seen, soak 2)

| Task | Stack | Lowest free | Note |
|---|---|---|---|
| loopTask | 8 KB | 5.6 KB | fine (Devices reply not exercised here) |
| async_tcp | 16 KB | 15.5 KB | **no phone was connected**, so not representative; measure with a phone before shrinking it (fix 3) |
| wifi | | 4.7 KB | fine, even with the 528-byte frame on it |
| nimble_host | | 2.8 KB | fine |
| tiT (lwIP) | | 1.6 KB | fine |
| IDLE0 / IDLE1 | | 0.4 / 0.5 KB | normal for idle tasks |

### After fixes 1 and 2

- **Full tables, demo mode** (64 APs + 128 clients, filled with
  `demo.stress`, 5 rounds): the whole list arrived every time, in 12 pages,
  the biggest 4.4 KB. Lowest free memory stayed at 65.8 KB (it dropped to
  17.6 KB before the fix).
- **Size guard** (`sys.bigreply`, test builds only): replies of 4, 16 and
  30 KB went through; 45 and 80 KB came back as
  `"reply too large for free memory, try again"` and the board kept
  running.
- **Soak 3 (30 min real radio + 5 min flood, serial)**, the same setup
  that crashed in soak 1, with the Devices list fetched every 30 s: **no
  crash**. The real list grew to 38 APs + 94 clients (21 KB in total,
  which the old single reply could not have carried). The lowest free
  memory was 30.8 KB, up from 17.6 KB. In the flood phase, the full table
  (44.7 KB of JSON) came through in pages. The 12 timeouts in the flood
  bursts came from the test, not the board: 14 commands sent at once
  overflow the board's 256-byte USB-serial receive buffer while it is busy
  printing replies, so some lines never arrive. Over WiFi, the bus answers
  "busy, try again" instead.

### After fixes 3 and 4

- **Steady state** (fresh boot, real radio): idle 83.7 KB free (was
  76.4), sniffer + BLE + monitor mode 50.0 to 50.5 KB free with a 31.7 KB
  largest block (was 42.7 / 24.5 KB). Three WiFi scans in a row while
  monitor mode was armed left free memory unchanged.
- **Radio rules**, checked on the DevKit: a scan is refused while the
  packet monitor runs without monitor mode ("stop the packet monitor
  first"), borrows the sweep when monitor mode is on and gives it back;
  Hunt and the packet monitor are refused during a scan; a scan and the
  packet monitor are refused during Hunt ("Hunt mode is using the radio;
  leave Hunt first"; before, a scan with monitor mode on silently ended
  the hunt). `radio.status` reported the right holder at every step. The
  hotspot-channel-change path can't be exercised until Stage 7 adds
  station mode.
- **Black-box test** (full run, serial): 36 passed, 0 failed, 2 skipped.
- **Soak 4** (30 min real radio + 5 min flood): no crash, all WiFi scans
  fine, full tables (44.8 KB of JSON) delivered in pages. But free memory
  **stepped down by about 8 KB over ~100 s** while the list grew from 54
  to 70 clients, with a low point of 17.9 KB, then stayed flat at about
  41.8 KB; it came back once listening stopped. The size guard refused one
  reply during the dip ("W bus" in the log), as designed. The likely
  cause (not proven) is the WiFi driver's *dynamic receive buffers*: in
  busy air the driver takes up to 32 of them (~1.6 KB each) from the heap
  while frames wait to be handled, and this Arduino core is prebuilt, so
  their number can't be lowered without building ESP-IDF ourselves.
  Defence for now: paged replies, the 12 KB floor in the size guard, and
  keeping loop() quick so frames don't wait. Worth a follow-up: log free
  memory against the sniffer's frames per second to confirm.
- **AsyncTCP stack:** 13.5 KB of 16 KB still free after the soak, but
  still with no phone connected. Measure with a phone before shrinking it.

### Phone session (2026-12-04)

With the owner's phone on the hotspot (every tab, a scan, Devices + BLE +
monitor mode, page reloads) and the stress build recording over USB:
- The AsyncTCP task used at most **2.9 KB** of its 16 KB stack, so it is
  now 8 KB (`-DCONFIG_ASYNC_TCP_STACK_SIZE=8192`): idle free memory 91.6 KB.
- Free memory with the phone connected and everything running was 34 to
  47 KB (largest block 16 to 22 KB, low point 17.1 KB), and **the board
  rebooted once**. Core dump: `loop()` → `bus::process` → `hello` reply →
  web sink → `AsyncWebSocket::text` copying the reply → `operator new`
  failed → `abort()`. The bus guard had passed the reply, but the
  WebSocket's own copy then found no block big enough. Fixed: the web sink
  now checks for that copy right before making it (`web_server.cpp`) and
  answers "low on memory, try again" (with the request's id) instead.
- Remaining risk: other libraries still allocate with `new` (NimBLE per
  advert, the WebSocket per message), so a deep enough dip in busy air can
  still reboot the board. The heap floor and the 8 KB won back make that
  much less likely; the next step if it recurs is to stop the BLE scan
  automatically when free memory falls below ~20 KB.
