# DeadPixel — Roadmap & 1.0 Timeline

Planning assumptions: solo, spare-time pace (~8–10 hrs/week), real
embedded-C++ learning curve. Dates are targets/checkpoints, with buffer
built in. The milestone releases exist to keep momentum visible.

## Update 2026-12-13: v1.0 ships early, headless only

The owner moved v1.0 up to **Dec 19, 2026** as the first public release:
the headless DevKit build with everything through Stage 7, the opt-in
Network Check-up, "what changed" alerts and the Stage 8 pieces that are
merged by the code freeze (Dec 16, noon). Whatever misses the freeze, the
CYD and DevKit + OLED builds on the web flasher, guided labs and the
packet anatomy view move to v1.1 and later. The phases below are the
original plan, kept for the record.

## Original target: v1.0 — week of Aug 23, 2027

## 1.0 scope (what "done" means)
Both build targets working (headless + 2.8" CYD); full WiFi passive
suite; BLE recon; on-network discovery; storage/history + report and
PCAP/Wigle/JSON export; installable synthwave PWA phone UI; CYD
on-device UI; web flasher + docs site; polish + enclosures; license
chosen and applied.

## Phases & milestones
### Phase 1 — First light · Dec 2026 → end of Jan 2027  (Stages 0–2)
Scaffold, dual-target build + CI, phone PWA shell, WiFi AP scan.
Non-code quick wins now: choose license; reserve GitHub org, email,
social handles.
→ **v0.1 "it scans"**

### Phase 2 — The engine · Feb → end of Mar 2027  (Stages 3–5)
Promiscuous sniffing framework + channel hopping; WiFi sniffing tools;
defensive detectors; monitor mode. The core value.
→ **v0.3 alpha**

### Phase 3 — Breadth · Apr → end of May 2027  (Stages 6–8)
Bluetooth recon; on-network discovery; storage/history; export
(PCAP/Wigle/JSON) + findings report. Headless feature-complete.
→ **v0.5 beta**

### Phase 4 — Screen & shell · Jun → end of Jul 2027  (Stages 9 + 11 + web)
CYD on-device UI; polish/config/power; enclosures; website + web flasher
+ docs site.
→ **v0.9 release candidate**

### Phase 5 — Launch · Aug 2027
Beta testers, bug fixes, flashing guide, demo video.
→ **v1.0 · week of Aug 23, 2027**

## Learning layer (decided 2026-12-02)
DeadPixel is also a learning device: it explains what you are looking
at, in plain English, as you use it. All explanations live in one shared
file, `data/learn.json` (title / what / why per entry), so the phone app,
the CYD screen and the website teach with the same words.

| Item | What | When |
|---|---|---|
| ⓘ explanations | Every UI field gets a tappable ⓘ with a two-line "what it is / why it matters". | From Stage 3 on, every new field; Stage 1–2 fields retrofitted in Stage 3. |
| Explain this finding | Each detection (deauth flood, rogue AP, evil twin, tracker) opens a card: what the attack is, how it works, how to defend, what the frames look like. | Done for the WiFi detectors (Stage 5) and Bluetooth trackers and beacons (Stage 6). |
| Learn mode toggle | Optional narration in the live log ("Beacon from your router, sent ~10×/second to announce itself"). Off for experienced users. | Later, after Stage 5. |
| Guided labs | Short missions using only your own gear ("find your router's channel and why it's crowded", "watch your phone randomize its MAC"), with synthwave badges. | v1.0 headline candidate. |
| Packet anatomy view | Tap a captured frame to see it split into labelled fields, like a simple Wireshark. | v1.0 headline candidate (builds on the Stage 3 frame pipeline). |
| Voices | Pick how DeadPixel talks: Plain (default), Pixel Pete (laid-back surfer) or Chad Wave (beach lifeguard). Same facts, different style; safety and legal text always plain. Spec: `docs/voices.md`. | Later, with learn mode (after Stage 5). |
| Glossary on the website | deadpixelsc.tools/learn, generated from the same `learn.json`. | Later, alongside the docs site. |

## Phone UI plan (decided 2026-12-03)
Done in the UI polish update before Stage 4: collapsible sections, themes
(Synthwave, Terminal, Outrun Sunset; Daylight and Low-light red are easy
adds later), bottom tab bar (Scan · Monitor · Devices · Log · Settings),
LINKED / RECONNECTING badge with auto-reconnect.

| Item | What | When |
|---|---|---|
| Signal bars + colors | Bars plus a word (Strong / Good / Fair / Weak); the dBm number stays, small, beside it. | Done (4b) |
| Sort, filter, search | Sort networks/devices by signal, name, channel, devices or last heard; filter open/WEP, hidden, nicknamed; search by name, vendor or MAC. | Done (4b) |
| Device nicknames | Name your own gear; stored on the board, keyed by MAC (a private phone address is already unique to one network, so the MAC alone is enough), with an ⓘ on why rotating MACs make a phone "disappear". | Done (4b) |
| Hunt mode | Tap a network or device for a big live signal meter while you walk around to find it. Teaches how RSSI works. | Done (4b) |
| Haptic buzz + sound | Optional alert when something new or suspicious appears. | Done (Stage 5): buzz on Android, beep everywhere |
| Glitch touches | Subtle CRT / pixel-glitch transitions, always with a "reduce motion" switch (and respecting the phone's own setting). | Later polish (Stage 11) |

## Boards and feature tiers (decided 2026-12-03)
DeadPixel will run on more boards, and better boards unlock more
features. Same code and phone UI everywhere; the board tells the phone
what it can do. Full spec: `docs/boards.md`.

| Tier | Boards | Unlocks | When |
|---|---|---|---|
| Base | WROOM-32 DevKit, 2.8" CYD | Everything in v1.0 (and Classic Bluetooth, 6b, which newer chips lack) | Today |
| Plus | ESP32-S3 with 8 MB PSRAM | Much bigger device lists, long history, large capture buffer, BLE 5 listening, native USB | After Stage 8; bonus target for v1.0, not a promise |
| Dual-band | ESP32-C5 (NM-CYD-C5 style) | 5 GHz passive scan, sniffing and detectors, WiFi 6 | 1.1+, after an Arduino core 3 migration |

Order: review fixes 1-4 → board profile refactor (capability flags and
list sizes per board, `caps` in `hello`/`sys.info`; no new board yet) →
Stage 7 → Stage 8 → Plus → Dual-band after v1.0. Passive-only on every
tier: a better board listens to more, it never transmits more.

## Next ideas (owner's list, 2026-12-05)
Feature ideas collected after Stage 7, in the owner's priority order. Not
scheduled yet; they fit around the Network Check-up and the CYD screens.
All passive, like everything else. On Base boards they follow the "one
radio mode at a time" rule and the ~35 KB free-heap budget: every list is
paged, every buffer is sized in the board profile. Effort uses the same
**S / M / L** scale as "Beyond v1.0" below.

| Priority | Idea | What | Effort | Depends on / notes |
|---|---|---|---|---|
| High | Trusted networks + "what changed" alerts | Trust your router and tap "This is normal"; DeadPixel then tells you what changed: security got weaker, WPS switched on, a new device joined your WiFi, new networks next door. Spec: `docs/what-changed.md`. | M | Builds on trusted networks (Stage 5) and the LAN watcher (Stage 7). Under 1 KB of flash settings, written only when you tap. |
| High | Session timeline | First seen / last seen for every network and device, plus a "while you were away" summary when the phone reconnects. | M | Stage 8 history. Needs flash storage with a wear plan (batch writes, ring file in LittleFS) and must not hold big lists in RAM. |
| High | Findings summary card | One plain-language card at the top of Monitor: "All quiet", or "2 things worth a look", each linking to its explain card. | S | Alerts (Stage 5); better once "what changed" and the timeline exist. |
| High | Channel occupancy over time | The Scan tab (networks per channel) and Monitor tab (frames/s per channel) already have live bar charts. New part: a short history per channel and a "quietest channel for your router" tip. | S | A few hundred bytes of RAM for a small per-channel history. |
| Medium | Randomised-MAC grouping | Group private (randomised) phone addresses that are probably the same phone, using what's in their probe requests, so one phone doesn't look like ten. Labelled as a best guess. | M | Stage 4 device table. |
| Medium | Hunt with sound | Hunt mode (4b) plays a Geiger-style click that speeds up as the signal gets stronger, so you can walk toward a device without watching the screen. | S | Hunt mode, the phone's existing beep. |
| Medium | Export filters | Export only the last 30 minutes, only alerts, or only what's new since you last checked. | S | Stage 8 export. |
| Medium | Battery status | Battery level on the phone, OLED and CYD screens. | S | Needs extra hardware on the DevKit (a voltage divider to an ADC pin); feature code checks a board capability flag. |
| Later | GPS geotag | Tag networks with location for maps and Wigle export. Same as "Wardrive mode" below. | M | Stage 8 export; the phone's GPS or a GPS add-on (1.1+). |
| Later | Multi-board over ESP-NOW | Several boards report to one dashboard. Same as "Multi-board mesh" below. | L | Monitor mode, Stage 8 history. |

## Deferred to 1.1+ (keeps 1.0 achievable)
GPS; CC1101 sub-GHz RX; cross-radio correlation + presence timeline;
multi-node ESP-NOW mesh + RSSI triangulation; plugin/module API; the
Dual-band tier (ESP32-C5 / NM-CYD-C5) and Plus-only features (ESP32-S3),
see `docs/boards.md`; 3.5" CYDs.

**From RC1 testing (2026-12-16/17), for v1.1:**

| Idea | What | Effort |
|---|---|---|
| Bluetooth spam alert | Warn when lots of new Apple / Fast Pair pop-up adverts appear within a few seconds (a "BLE spam" attack nearby). Today a flood correctly raises no tracker alert, but nothing says it's happening. Listen-only, like the rest of the BLE scan. | S |
| Trust a whole network name | When you trust a radio, offer "also trust the other radios using this name right now", so homes with an extender or mesh don't get an "unknown radio" alert for their own gear. | S |
| Tappable severity tags | Tapping an "Info / Low / Medium" tag opens the same ⓘ card as the button next to the title (testers tapped the tag). | S |

**Security ideas for v1.1** (from outside review REVIEW003): a **random per-board hotspot password** made at first boot and handed over by USB (the web flasher reads it) or shown on the CYD screen, replacing the public `deadpixel` default (removes the setup race and the public-key setup link); flash encryption for the saved WiFi password; shorter history retention.

## Product hygiene (bake in from the start)
- GitHub repo from day one: semver, public changelog, issues, CI that
  builds both targets.
- Docs as you go (README, flashing guide, per-feature notes) — not at
  the end.
- Responsible-use disclaimer + LICENSE + CONTRIBUTING in the repo.
- Recruit 2–3 beta testers from the CYD/ESP32 community around v0.5.
- Launch assets: screenshots + a ~60-second demo of the phone driving a
  scan.
- Protect the schedule: buffer for debugging and life; ship the
  milestone releases to stay motivated.

## Definition of done (every stage)
Compiles BOTH envs, flashes, verified working from the phone, and
documented before moving on.

## Beyond v1.0 (ideas, not scheduled)
Ideas for after 1.0, in no particular order and with no dates. Everything
here stays **passive / observational**, like the rest of DeadPixel: no
transmitting attacks, no credential capture, no jamming. The one exception is
Part B of the Network Check-up, which sends ordinary connection requests to
devices on *your own* network; it is opt-in and fenced in (see its spec). Effort is a
rough guess at this project's pace: **S** = a weekend or two, **M** = a
few weeks, **L** = a month or more.

### Product
| Idea | What | Effort | Depends on |
|---|---|---|---|
| BLE tracker watch | Builds on the 1.0 BLE recon: spot AirTag-style trackers that keep showing up near you over time, plus a map of nearby BLE devices. Listen-only; DeadPixel never connects to, pings or interferes with a tracker. | M | Stage 6 (BLE), Stage 8 (history) |
| Network Check-up (Home Network Health Check) | Report card for *your own* network. Part A, listen-only: WPS on, old encryption (WEP/TKIP), crowded channel, weak spots. Part B, **active and opt-in** (a Settings switch plus an "I own this network" confirmation per network): DeadPixel joins your WiFi, lists every device, flags unknown ones, checks a short list of risky open ports (Telnet, UPnP, admin pages over HTTP, file sharing, cameras) and explains each finding with a fix. Own subnet only, rate-limited, never guesses passwords or exploits anything. Spec: `docs/network-checkup.md`. | L | Stage 7 (joining a network), Stage 8 (history + report), learn.json |
| Wardrive mode | Use the phone's GPS to tag networks as you move, show them on a map and export for Wigle. Listen-only; map tiles must work offline or be optional, since the SoftAP has no internet. | M | Stage 8 export, phone geolocation (GPS is on the 1.1+ list) |
| Multi-board mesh | Two or more DevKits act as sensors around a house and report to one dashboard over ESP-NOW. Extends the 1.1+ mesh item. | L | Monitor mode (Stage 5), history (Stage 8), ESP-NOW |

### Learning
| Idea | What | Effort | Depends on |
|---|---|---|---|
| DeadPixel Academy | A short guided course on the website; each lesson ends with "now try it on your board". Badges earned on the board sync to the site. | L | Guided labs, /learn glossary, learn.json |
| Challenge packs / CTF mode | Safe puzzles: you set up a *second board of your own* as a "suspicious" beacon or test device and use DeadPixel to find and identify it. The second board only beacons harmless, clearly labelled test networks you own; no attack frames, no fake login pages, never someone else's network. | M | Guided labs, Hunt mode, monitor mode |
| Classroom kit | A teacher guide for schools and maker clubs: lesson plans, a responsible-use talk, a parts list, and a setup that works offline in a classroom. | M | Academy content, responsible-use docs |

### Community & business
| Idea | What | Effort | Depends on |
|---|---|---|---|
| Kits for sale | A pre-flashed DevKit in a 3D-printed synthwave case, maybe with a sticker pack; a small merch store fits the brand too. | M | v1.0, enclosures (Stage 11), web flasher |
| DeadPixel One board | A custom badge PCB with screen, battery and buttons, built for DeadPixel. | L | CYD UI (Stage 9), sales interest from kits |
| Plugin / theme gallery | Community themes and voice packs, shared on the website. Voice packs follow the voices rules in `docs/voices.md`. | M | Plugin/module API (1.1+), voices, themes |
| Discord + short videos | A Discord community plus YouTube/TikTok shorts like "What your WiFi is saying". Run under the project persona only: no real names, faces or personal accounts. | S to start, ongoing | v0.5+ with something to show, persona accounts |
