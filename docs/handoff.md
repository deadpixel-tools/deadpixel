# Project Handoff: DeadPixel — Phone-Controlled ESP32 Passive-Recon Tool

## What I'm building
DeadPixel: an open passive-recon tool for others to flash, delivered as
ONE codebase with TWO build targets:
- Headless — bare ESP32 DevKit (WROOM-32), no screen, phone is the whole
  interface.
- CYD — 2.8" ESP32-2432S028, adds an on-device touchscreen UI on top of
  the same phone interface.
The board sits out of sight during authorized engagements and I drive it
from my phone. I'm building this to learn embedded dev and WiFi/BLE
internals. I'm newer to C++/embedded but comfortable in PlatformIO and I
can solder. Explain design choices as we go; keep steps incremental.

## Branding — DeadPixel (LOCKED)
- Name: DeadPixel. Use consistently across the phone UI, CYD screen,
  docs, and flasher. Domain: https://deadpixelsc.tools/
- Logo: a 5×5 grid of neon pixels in the synthwave palette, each pixel
  carrying a CRT magenta/cyan chromatic split; a single black "dead"
  pixel dead-center carries the same split. Dark rounded "badge"
  background, with a transparent variant. Scales from header to a 32px
  favicon (use the 3×3 favicon at tiny sizes).
- Motif: the dead pixel IS the loading/activity indicator. Show the
  animated loader whenever a scan/recon task is running — a glitch
  "signal tear" plus a cyan scanline sweep = work in progress.
- Type: Orbitron for the wordmark and headings; clean monospace for body
  and the terminal-style log. Self-host Orbitron (no CDN).
- Delivery: all assets are pure SVG with embedded CSS animation (no
  JavaScript), self-hosted in firmware LittleFS and on the site.
- Asset kit (SVG, in hand):
  - deadpixel-mark.svg — primary mark, static glitch (badge)
  - deadpixel-mark-transparent.svg — primary mark, transparent
  - deadpixel-mark-clean.svg (+ -transparent) — calm mark, no glitch
  - deadpixel-wordmark-stacked.svg — mark + DEADPIXEL lockup (header/docs)
  - deadpixel-favicon.svg — simplified 3×3 tab icon
  - deadpixel-signaltear-animated.svg (+ -transparent) — loading screen /
    animated icon
  - deadpixel-signaltear-static.svg — frozen frame for non-animating spots
- Palette (hex): bg #0d0221 / #1a0b2e; magenta #ff2e97; cyan #00f0ff;
  purple #b14aed; pink #ff6ac1; orange #ff8a3d; blue #4d79ff.

## Hardware
- Headless: ESP32 DevKit, ESP32-WROOM-32, CP2102 USB. I have three. Lots
  of free GPIO; no screen/SD/GPS onboard.
- CYD: ESP32-2432S028, same WROOM-32 chip, 320x240 ILI9341 display,
  XPT2046 resistive touch, built-in microSD, RGB LED. Tight GPIO budget.
- Optional add-ons (optional, not assumed): GPS (UART), CC1101 sub-GHz
  RX (SPI), microSD (SPI, built-in on CYD), LiPo + charger. Easier on
  the headless board — note GPIO contention on CYD.
- PlatformIO board ids: `esp32dev` (headless), `esp32-2432S028`-ish
  (CYD) — confirm with me.

## Build targets & shared architecture
Both boards are the same WROOM-32, so the recon engine, command
protocol, and phone web UI are identical; only the CYD adds a screen.
- One repo, two PlatformIO environments (`[env:headless]`, `[env:cyd28]`)
  via build flags + source filters.
- Layers: core/ (recon engine, command+event bus, JSON protocol,
  storage, config) → transport/ (web server + WebSocket, optional BLE)
  → frontend/ (views). Phone web UI and CYD screen UI are both views on
  the same bus — no core logic in either.
- hal/ abstracts pins, status LED, storage (LittleFS vs CYD SD), and
  display/touch (CYD only).
- CI compiles BOTH environments from Stage 0 so CYD never bit-rots.

## Dev environment
- VS Code + PlatformIO, Arduino framework, Windows host.
- CP2102 boards may need the Silicon Labs CP210x VCP driver on Windows —
  flag if the upload port isn't found.
- My PC's built-in Bluetooth is unreliable; I'll test from my phone.

## Control architecture (phone side)
The phone control channel IS the UI (the headless board has no screen).
Build it first.
- Primary: WiFi + web UI. ESP32 as SoftAP (optionally joins a network on
  site); async web server serves a single-page UI; WebSocket for live
  status + command/response. JSON protocol: {command, params, request
  id} with matching responses/events.
- The web UI is a PWA: installable (add-to-home-screen), app-like, works
  offline on the SoftAP.
- Alternative: BLE GATT (iOS Safari has no Web Bluetooth, so needs a
  native/generic app). Keep the command layer transport-agnostic.

## Visual design — synthwave / vaporwave
Apply to BOTH the phone web UI and the CYD screen.
- Palette: near-black deep-purple bg (#0d0221 / #1a0b2e); neon accents —
  magenta (#ff2e97), cyan (#00f0ff), purple (#b14aed); pink→orange
  sunset highlights.
- Motifs: perspective horizon grid, sunset header, subtle CRT scanlines
  (keep readable), the DeadPixel mark in the header, the animated loader
  for scans in progress. Neon glow on headings/buttons/active states.
- Type: Orbitron for headings/wordmark, clean monospace for body and the
  terminal-style live log.
- IMPORTANT (web UI): on the SoftAP there's no internet, so all CSS,
  fonts, logo, and assets must be self-hosted on the device (firmware /
  LittleFS) — no CDN or Google Fonts. Keep assets small; inline CSS, no
  heavy frameworks.

## In scope — capabilities (all passive / observational, identical on both targets)
WiFi:
- AP scanner (SSID/BSSID/channel/RSSI/encryption)
- Vendor/OUI fingerprinting
- Channel occupancy meter
- Promiscuous packet monitor (count/classify)
- Probe request sniffer (sought SSIDs + client MACs)
- Client/station mapper
- Hidden SSID reveal
- Beacon inspector (channel, encryption, WPS, rates, vendor)
- Rogue AP / evil-twin detector (defensive)
- Deauth/attack detector (defensive)
- RSSI tracker / fox-hunt
- Monitor mode: keep the detectors running persistently and raise alerts
  to the connected phone + status LED
Bluetooth:
- Enriched BLE scan (names, services, mfr data, address type)
- Classic BT discovery
- Tracker/AirTag detection
- BLE device tracker
On-network (station mode):
- Passive LAN discovery (mDNS/SSDP/NetBIOS, no probes sent)
- Broadcast/DHCP watcher
Output:
- Session history: log each device with first/last-seen timestamps
- Findings report (synthwave HTML/PDF) + exports: PCAP (Wireshark),
  Wigle CSV (wardriving), JSON
Hardware-dependent (only once wired):
- GPS (geotag, wardriving CSV)
- CC1101 sub-GHz receiver (RX-only)

## Out of scope — do NOT implement
- Deauth / disassociation transmission or any RF jamming.
- Evil twin / rogue AP or any credential-capturing captive portal.
- WPA handshake / PMKID capture (attack prep, not recon).
Leave a documented, unimplemented stub where such a handler would attach
if ever needed, but do not fill it in. I'll study the MIT-licensed
open-source implementations (ESP32-DIV, ESP32 Marauder) and handle
anything like that myself.

## Legal / operational
Authorized engagements only, with written authorization, on networks I
own or am contracted to test, following local RF regulations. License:
GPL-3.0 (firmware), CC BY-SA 4.0 (docs); name + logo reserved — decided 2026-12-02.

## Staged build plan
One codebase, headless-first. Each stage must compile BOTH envs, flash,
and verify from my phone before the next. Every tool gets a JSON command
and a synthwave view.

Stage 0 — Foundation & dual-target scaffold: repo + platformio.ini with
  both envs, build flags, src filters; core/transport/frontend/hal
  layout; both boards boot; serial + status LED; CI builds both.
Stage 1 — Control channel + phone UI shell (shared): SoftAP, web server,
  WebSocket, command/event bus, synthwave PWA shell (installable,
  offline, DeadPixel branding + animated loader), live log, telemetry.
Stage 2 — Core WiFi scan (shared): AP scanner, OUI fingerprinting,
  channel occupancy.
Stage 3 — Passive sniffing infra (shared): promiscuous framework +
  channel hopping; packet monitor as first consumer.
Stage 4 — WiFi sniffing tools (shared): probe sniffer, client/station
  mapper, hidden SSID reveal, beacon inspector.
Stage 5 — Defensive detectors + monitor mode (shared): rogue AP /
  evil-twin detector, deauth detector, RSSI fox-hunt; persistent monitor
  mode with phone + LED alerts.
Stage 6 — Bluetooth recon (shared): enriched BLE scan, device tracker,
  AirTag detection, classic BT discovery.
Stage 7 — On-network discovery (shared): station mode; passive LAN
  discovery; broadcast/DHCP watcher.
Stage 8 — Storage, history & export (shared): LittleFS then SD; session
  history (first/last-seen); findings report (HTML/PDF) + PCAP / Wigle
  CSV / JSON export to the phone.
Stage 9 — CYD on-device UI (CYD only, additive): TFT_eSPI + XPT2046 (or
  LVGL) screen views on the SAME command/event bus; synthwave on screen.
Stage 10 — Hardware add-ons (mostly headless): GPS, CC1101 RX; note CYD
  GPIO contention.
Stage 11 — Polish: config persistence, power mgmt, enclosures for both.

## Goals / roadmap (post-v1 — not for the first build)
- Cross-radio correlation: recognize one device across WiFi + BLE, with
  a rich presence timeline built on session history.
- Multi-node sensor net: several headless boards over ESP-NOW reporting
  to one phone, with RSSI triangulation to locate a device.
- Plugin/module API so others can add passive recon modules.
- Distribution: web flasher with a board-selector + a real docs site
  (deadpixelsc.tools).
- More board targets: NM-CYD-C5 (ESP32-C5), ESP32-S3, 3.5" CYDs.
- Full brand rollout: DeadPixel logo, favicon, and consistent synthwave
  branding across UI, docs, and flasher.

## Questions to ask me before writing code
1. Confirm board ids and flash size for both boards.
2. Prototype on the headless board first? (recommended)
3. WiFi web UI to start (recommended) or BLE?
4. SoftAP only, or SoftAP+STA so on-network recon works too?
5. CYD on-device UI: LVGL or TFT_eSPI + touch?
