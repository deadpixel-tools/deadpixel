# DeadPixel "What changed" alerts (trusted networks, part 2)

Status: **steps 1-3 built** (2026-12-10: trusted-radio fingerprint +
`security_down` / `security_up` / `wps_on` / `radio_changed`; "This is normal"
+ the What changed card + `new_neighbors` counter; 2026-12-14: Network tab
NEW tags + `new_lan_device`). Step 4 is still spec only. It is
the top item of the "Next ideas" list in `roadmap.md`.

## The idea in one paragraph

Today you can trust your router's radio, and DeadPixel uses that for one
thing: flagging *another* radio that copies your network's name (`rogue_ap`).
This feature takes trust one step further. When you trust a network,
DeadPixel also remembers **how it normally looks**: its security, WPS, its
channel, its maker. You can also tap **"This is normal"** on the Monitor tab
to remember which networks are usually around, and (while joined) which
devices are usually on your own network. After that, DeadPixel tells you
**what changed**: your router suddenly dropped to weaker security, WPS got
switched on, a new device joined your WiFi, a network you've never seen
showed up next door. Everything is still **passive**: it compares what it
already hears with what you said was normal.

## Why it matters (the "teach" part)

Most home-network problems aren't dramatic attacks. They are changes nobody
noticed: a router update that turned WPS back on, someone switching the
network to "WPA2/WPA3 mixed" to make an old printer work, a smart plug a
housemate added. "What changed" turns DeadPixel from "here's a list of
everything" into "here's the one thing that's different", which is much
easier for a beginner to act on. Each change gets an "explain this finding"
card like the existing detectors.

## Guardrails

- **Listen only.** Nothing new is transmitted. Changes on the air come from
  beacons the sniffer already hears; changes on your network come from the
  passive LAN watcher (Stage 7), which only copies frames that pass by.
- No connecting to routers, no logging in to admin pages, no "fix it for
  you". The card says what to change and where; you do it.
- Base boards keep **one radio mode at a time**: air checks only run while
  WiFi listening is on (Devices, packet monitor, monitor mode); LAN checks
  only while joined. The Monitor card says which half is paused and why.

## How "trusted" and "normal" are set

Three layers, each one a deliberate tap. Nothing is trusted automatically.

| Layer | How you set it | What it remembers |
|---|---|---|
| **Trusted radio** (exists today) | Devices tab → tap your network → "Trust this network", or "It's mine: trust it" on a rogue AP alert | BSSID + name (today), **plus a fingerprint (new)**: security bits, PMF required/capable, WPS on/off, channel, country code, maker prefix |
| **Normal surroundings** (new) | Monitor tab → "What changed" card → "This is normal" | The BSSIDs of the networks heard right now (up to `kMaxAps`, 64 on Base) |
| **Normal devices on my network** (new) | Network tab, while joined → "These are all mine" (or per device: "Mine") | MAC addresses of the devices the LAN watcher has heard on that network |

Every alert below has a **"That's fine, update normal"** button, which
overwrites the remembered value for that one item. "Forget normal" on the
card clears layers 2 and 3. Untrusting a radio clears its fingerprint.

## What it watches for

Checks run inside the monitor's existing 2-second sweep of the device table
(no new task, no new timer). A change must be seen in **3 beacons in a row**
before it counts, so one garbled frame never raises an alert.

| Kind (alert id) | When | Severity |
|---|---|---|
| `security_down` | A trusted radio's security got weaker: WPA3 → WPA2/WPA3 mixed or WPA2, WPA2 → WPA or WEP or open, PMF required → optional | warn |
| `security_up` | Security got stronger (good news, still worth knowing it changed) | info |
| `wps_on` | WPS was off and is now on | warn |
| `radio_changed` | Channel, country code or maker prefix changed | info (channel moves are normal for "auto channel" routers; the card says so) |
| `trusted_quiet` | A trusted radio hasn't been heard for 10 min while the sweep covers its channel | info (router off, moved, or out of range) |
| `new_neighbors` | Networks not in "normal surroundings" | **not an alert**: a counter on the card, "3 new networks since you set normal", tap for the list |
| `new_lan_device` | A MAC not in "normal devices" shows up on your joined network | info; the card says if it's a *private* (randomised) address, which is often your own phone after it rotated |
| `new_wifi_client` | A device not seen before links to a **trusted** radio (heard over the air) | info, at most one alert per 10 min, summarised ("2 new devices joined Home-WiFi") |

The existing alert rules apply: one alert stays one alert while evidence
keeps coming; after 2 quiet minutes a repeat is a new alert; alerts live in
RAM (20 slots) until Stage 8 history.

## Storage and RAM budget

Base boards have ~35-45 KB of free heap with Bluetooth on, so the budget is
tight on purpose.

| What | Where | Size |
|---|---|---|
| Trusted radio fingerprint | new key `fp` in the existing `dp_trust` namespace, one 8-byte record per trusted radio in the same order (sec, PMF, WPS, channel, country ×2, flags, version); the old `all` blob is untouched | 16 × 8 = **128 B** |
| Normal surroundings | new NVS blob `dp_norm` key `aps`: BSSIDs only | 64 × 6 = **384 B** |
| Normal devices | `dp_norm` key `lan`: one list for the saved network (`dp_net`), MACs only | 32 × 6 = **192 B** |
| "Already told you" flags | RAM bitmaps, one bit per device-table slot | **~30 B** |
| Code | firmware flash | a few KB |

- **RAM:** the lists are read into RAM once at boot (~700 B total, a static
  array, no heap churn). Lookups are a linear scan of at most 64 entries
  every 2 s, which is nothing.
- **Flash wear:** NVS is written **only when you tap** ("Trust", "This is
  normal", "update normal", "Forget"). Apart from the one-time fingerprint
  after an update (below), nothing is written automatically, so wear is
  not a concern (NVS spreads writes anyway). The session timeline
  idea is different: it writes on its own and needs its own wear plan.
- **Plus boards** (S3 + PSRAM) can raise the list sizes through the board
  profile; the code reads `board::kMaxAps` / `kMaxLanHosts`, never a board
  name.
- Updating is safe: boards with trusted radios but no `fp` key just have
  no fingerprint yet. It is taken the first time that radio is heard after
  the update and saved once (the only automatic write, one per radio, ever);
  only then can it raise `security_down`.

## Phone UI

**Monitor tab**, new card "What changed", under the alert list:

```
 WHAT CHANGED                                    ⓘ
 ┌───────────────────────────────────────────────┐
 │ Normal set 2 h ago · 14 networks · 9 devices  │
 │ ⚠ Home-WiFi: security dropped WPA3 → WPA2     │
 │ ● 3 new networks nearby              [show]   │
 │ ● 1 new device on Home-WiFi          [show]   │
 │                                               │
 │ [ This is normal ]        [ Forget normal ]   │
 └───────────────────────────────────────────────┘
```

- Before anything is set: "Nothing to compare with yet. Trust your router
  on the Devices tab, then tap 'This is normal'."
- While Bluetooth or a joined network has the radio: the usual "One radio
  mode at a time" note, naming which half is paused.
- **Network tab:** each device row gets a small **NEW** tag if it isn't in
  "normal devices", and a "These are all mine" button at the top.
- **Devices tab:** the network inspector of a trusted radio shows "Normal:
  WPA3, WPS off, ch 6" next to what it hears now, mismatches highlighted.
- **Demo mode:** separate RAM lists (like trusted networks today). A scene
  beat can be added later where a made-up router drops to WPA2.

## Learn text (`data/learn.json`)

Following the help-card style (one short what, one short why):

| Key | What | Why |
|---|---|---|
| `what_changed` | DeadPixel compares what it hears now with what you said was normal. | Problems often start as a quiet change nobody noticed. |
| `set_normal` | Saves the networks and devices around you right now as "normal". | Only tap it when you're somewhere you know, like home. |
| `find_security_down` | Your trusted network now uses weaker security than before. | Weaker security is easier to break. Check your router's WiFi settings. |
| `find_wps_on` | WPS, the "push a button to connect" feature, is now on. | WPS has known weaknesses; most homes don't need it. Turn it off in the router. |
| `find_radio_changed` | Your router moved channel or changed another basic setting. | Usually the router picking a quieter channel by itself. Worth a look if you didn't expect it. |
| `find_new_lan_device` | A device DeadPixel hasn't seen before is on your network. | Check it's yours: a new gadget, a guest, or your phone with a fresh private address. |
| `private_mac` | This address is "private": the phone made it up. | Phones change these so they're harder to track, so one phone can look like a new device. |

Each `find_*` entry also gets `defend` and `frames` like the existing
detector cards. Safety text stays plain in every voice.

## Commands (sketch)

- `norm.set` snapshot surroundings (and LAN devices if joined)
- `norm.forget`
- `norm.accept {kind, bssid | mac}` "That's fine, update normal"
- `norm.status` counts + the new-neighbor / new-device lists (paged, 16 at a
  time like every other list)
- Event `norm.changed` when the counts change
- Fingerprint added to `trust.list` entries

## Build order (small steps)

1. Fingerprint on trusted radios + `security_down` / `security_up` / `wps_on`
   / `radio_changed` alerts, with learn text. Testable in demo mode with
   `monitor.test`.
2. "Normal surroundings" + the What changed card + `new_neighbors` counter.
3. Network tab NEW tags + `new_lan_device`.
4. `new_wifi_client` and `trusted_quiet` (needs care so the sweep's
   channel visits don't cause false "quiet" alerts).

Each step: all envs compile, unit tests for the comparison logic (pure
functions, in `test/common`), checked in demo mode and from the phone.

## Later, with Stage 8 history

"While you were away" (the session timeline idea) can list these changes
with times, and the findings summary card can lead with them. Neither is
needed for the first version.
