# DeadPixel: start here

**DeadPixel is free, open firmware for an inexpensive ESP32 board.** It listens to WiFi and Bluetooth around you, alerts your phone to attacks and trackers, and explains everything in plain English. Passive by default. Website: https://deadpixelsc.tools/

## What makes it different

- **A first tool.** Built for people new to wireless security. An ⓘ on every field.
- **Defensive.** Monitor mode is a pocket WIDS (wireless intrusion detection system): deauth floods, rogue APs, evil twins, trackers.
- **No attack features.** That's the point. Marauder, Bruce and Flipper-style tools are a great next step once you know what normal looks like.
- **Clean-room.** Written from scratch. No code from proprietary firmware (such as HaleHound) and no attack code ported from other projects.

## Read next

| Doc | What's in it |
|---|---|
| [`handoff.md`](handoff.md) | Full build spec: architecture, stages, in and out of scope |
| [`roadmap.md`](roadmap.md) | Milestones to v1.0 |
| [`boards.md`](boards.md) | Boards and tiers |
| [`network-checkup.md`](network-checkup.md) | The one opt-in active mode |
| [`branding.md`](branding.md) | Logo, palette, type, motion |
| [`../CLAUDE.md`](../CLAUDE.md) | Decisions log and current status |

## Builds

| Build | Board |
|---|---|
| `headless` | ESP32-WROOM-32 DevKit, phone is the whole app |
| `devkit-oled` | DevKit + 0.96" OLED status screen |
| `cyd28` | 2.8" CYD (ESP32-2432S028) with a touchscreen app |

## Licence

Firmware GPL-3.0-or-later. Docs CC BY-SA 4.0. The name and logo are reserved ([`TRADEMARKS.md`](../TRADEMARKS.md)). Logo files: [`docs/brand/`](brand/).

## Guardrail

Never in this codebase: deauth or jamming, evil-twin or password-capturing portals, WPA handshake or PMKID capture. The only features that send beyond the hotspot are the active WiFi scan and the Network Check-up, and both are off until you switch them on.
