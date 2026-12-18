# DeadPixel Network Check-up

Status: **slices 1 to 6 built** (2026-12-09/10). Slice 1: build-order steps
1 and 2 (Part A report card, Settings switch, per-network permission,
reserved `net.*` names). Slice 2: the device sweep (ARP) from step 3, with
the ACTIVE badge. Slice 3: the port check (step 4) with a how-to-fix card
per service. Slice 4: a grade per device and an overall Part B grade from
the port check, and the router's UPnP port-forward list (read-only, part
of step 5). Slice 5: the one-shot mDNS/SSDP name questions, banners, and
the admin-page, camera and version findings. Slice 6: "unknown device"
findings and the spoof hints. Everything in steps 1-3 is now built.
Code: `src/core/net/checkup.*`, the only sender `src/core/net/net_probe.*`,
pure rules in `src/core/net/checkup_rules.*` (unit tests in
`test/common/test_checkup_rules`). Spec written 2026-12-03.

## The idea in one paragraph

You tell DeadPixel to join **your own** home WiFi. It then makes a list of
every device on that network, points out the ones you don't recognise,
checks each device for a short list of commonly risky open doors (Telnet,
UPnP, admin pages without HTTPS, file sharing, and so on), and gives you a
report card. Every finding comes with an "explain this finding" card in plain
English: what it is, why it matters, and how to fix it. It is the on-network
half of the **Home Network Health Check** idea that was already in the
roadmap; the other half (what your router broadcasts over the air, such as
WPS or old encryption) stays listen-only and is described below too.

## Why this one is different: it is *active*

Everything DeadPixel does today is **passive**: it only listens. A port check
is **active**: the board sends small connection requests to other devices and
looks at how they answer. That is normal, legitimate network admin work, but
it is also what an attacker does first, and on a network you don't own it can
be against the law or your internet provider's / school's / employer's rules.

So the check-up follows the same pattern as the active WiFi scan, only
stricter:

1. **Off by default.** It is a mode in **Settings** that you switch on
   yourself ("Network Check-up"). Until then the commands refuse to run.
2. **A permission confirmation, every network.** Before the first check-up on
   a network, the phone shows a locked, plain-voice warning:
   > *A check-up sends connection requests to every device on this network.
   > Only run it on a network you own or have written permission to test.
   > Running it on someone else's network can be illegal.*
   with a tick box "I own this network or have permission to test it". The
   answer is saved for **that network only** (its name + router BSSID). A new
   network asks again.
3. **Only the network it joined.** It never touches anything outside the
   board's own local subnet: no internet addresses, no other subnets, no
   public IP of your router.
4. **Gentle and slow on purpose** (see "Rate limits").
5. **Look, never touch.** No password guessing, no default-credential tries,
   no exploits, no changing settings on any device. See "Hard rules".

The DeadPixel headline stays true: **passive by default**. The check-up is an
opt-in tool for *your* network, and the docs, the phone UI and the website
must say so in those words.

## What it checks

### Part A: over the air (passive, no change from today)
Uses only what the router already broadcasts, which DeadPixel can already see
(Stages 2 to 4):

| Check | Finding |
|---|---|
| Encryption | Open, WEP or WPA (TKIP) on your network: "upgrade to WPA2/WPA3". |
| WPS | WPS switched on: "turn it off, the PIN is easy to guess". |
| Channel crowding | Many neighbours on your channel: "try channel 1, 6 or 11". |
| Weak signal | Your network is weak where the board sits. |
| Look-alikes | Any active DeadPixel alert (evil twin, rogue AP) naming your network. |

### Part B: on your network (active, opt-in)

**Step 1, device inventory.** Who is here?
- **ARP sweep** of the subnet: ask "who has 192.168.1.x?" for each address.
  Every device on a home network must answer ARP, so this finds almost
  everything. (ARP is the protocol that turns an IP address into a MAC address.)
- **Listen** to what devices announce about themselves: mDNS / Bonjour
  ("Living-Room-TV.local"), SSDP / UPnP ("I am a media renderer"), NetBIOS
  names and DHCP. This is the passive LAN discovery planned for Stage 7.
- **Ask once** with an mDNS and an SSDP query (one multicast packet each), so
  quiet devices introduce themselves.
- Each device gets: IP, MAC, maker (from the OUI list we already ship),
  name if it gave one, a type guess (phone, TV, printer, camera, router...)
  and your **nickname** if you set one (nicknames already exist from 4b).

**Step 2, port check.** A short, fixed list of ports, not all 65,535. A port
is a numbered "door" on a device; an open door means a program is listening
there. Each probe is a plain TCP connection that is closed again straight
away (a "connect check"); for text services we read the first line the
service says about itself (its "banner"), then hang up. On web ports
(80, 8080) the board sends one fixed HTTP `GET /` and reads the reply
(max 8 KB) to spot login pages, cameras and versions.

| Port | Service | Why it is on the list | Severity if open |
|---|---|---|---|
| 23 | Telnet | Remote login with no encryption; classic IoT malware entry point. | High |
| 21 | FTP | Logins and files sent in plain text. | Medium |
| 445, 139 | SMB / Windows file sharing | Fine on a PC you share files from; risky on anything else. | Info / Medium |
| 3389 | Remote Desktop | Remote control of a Windows PC. | Medium |
| 5900 | VNC | Remote screen, often with a weak or no password. | Medium |
| 22 | SSH | Normal on routers, NAS and Raspberry Pis; flagged only for info. | Info |
| 80, 8080 | Web page over HTTP | If it is a login/admin page, passwords travel unencrypted. | Low / Medium |
| 443, 8443 | Web page over HTTPS | Shown for info (admin pages are expected on the router). | Info |
| 1900 (UDP), 5000 | UPnP | Lets devices open holes in your router by themselves. | Medium |
| 554 | RTSP | Video streams, typically IP cameras; can be viewable without a password. | Medium |
| 1883 | MQTT | Smart-home message broker, often with no password. | Medium |
| 53 | DNS on a non-router | An unexpected DNS server on the network. | Low |
| 9100, 631 | Printer ports | Normal for printers; info only. | Info |

The list lives in one small table in the firmware (and its explanations in
`learn.json`), so it is easy to review and change. "Severity" is a starting
point; the rules below can raise or lower it.

**Step 3, findings.** Turn raw results into findings people understand:

| Finding | Rule (first version) |
|---|---|
| Unknown device | Not nicknamed and not marked "mine". New since the last check-up once history exists (Stage 8). |
| Risky service | Any port above at Medium or High, per device. |
| Admin page without HTTPS | Port 80 answers with a page whose title or form looks like a login. |
| UPnP is on | The router answers SSDP as an Internet Gateway Device. If it lets us *read* its list of port forwards, list them ("your router forwards port 3389 to Office-PC") without changing anything. |
| Camera stream exposed | RTSP open on a device whose maker or name says camera. |
| Old firmware hint | A banner shows a version string; we show it and say "check the maker's site for updates". No vulnerability database in v1. |
| Lookalike / spoof hint | Two IPs share one MAC, or the gateway's MAC changes during the check-up (possible ARP spoofing). |

Each finding has a **severity** (High / Medium / Low / Info), a **device**, and
an **explain card** with the same title / what / why / fix shape as the Stage 5
alert cards. Findings never say "hacked"; they say what is open and why it
could matter, because most open ports on a home network are just how a device
works.

**Tone for "suspicious".** A beginner seeing "UNKNOWN DEVICE" will panic. The
card explains the usual harmless reasons first (a phone with a private,
changing MAC address; a smart plug you forgot), then how to check (match the
MAC on the device's label or settings, turn things off one by one), and only
then the "if you still can't place it" advice (change the WiFi password,
check the router's client list).

## Hard rules (never, even later)

- **No password guessing** of any kind, including "try the default admin
  password". We may *tell* people that default passwords are a risk.
- **No exploits**, no vulnerability triggering, no "is it really vulnerable?"
  probes beyond reading a banner.
- **No changes** to any device: no UPnP `AddPortMapping`, no settings writes,
  no reboots.
- **Local subnet only.** Never scan the internet, other subnets, or the
  router's public address.
- **No traffic interception**: no ARP spoofing / man-in-the-middle, no DNS
  tricks. The check-up only talks to devices directly.
- Reserve `net.bruteforce`, `net.exploit` and `net.mitm` in the bus's
  out-of-scope list (`src/core/bus.cpp`), next to `wifi.deauth`, so they are
  refused with the usual "DeadPixel is passive-only" message.

## Rate limits and size limits

- At most **4 connections in flight** at once and at least **25 ms** between
  new probes. A full check-up of a busy home (30 devices × ~16 ports, about
  500 probes) then takes **roughly 1 to 3 minutes**, which is fine for a
  report card.
- Probe timeout **800 ms**; one retry for ARP only.
- Subnets larger than a /24 (more than 254 addresses) are capped to the /24
  around the board's own address, with a note in the report.
- One check-up at a time; **Stop** works instantly.
- Only on demand. No automatic repeat scans in v1 (a scheduled weekly check-up
  can come later, after people have used it).

## ESP32 limits (why it is designed small)

- **RAM.** The board has about 320 KB of RAM, and WiFi + the web server already
  use a lot of it. Keep a compact host table (about 64 hosts × ~48 bytes) and
  stream findings to the phone as events instead of building a big report in
  RAM. The phone (and later Stage 8 storage) holds the full report.
- **Network stack.** The ESP32's TCP/IP stack (lwIP) allows only a handful of
  open sockets and a small ARP table in this Arduino core, so connections are
  made a few at a time and closed straight away. This is the main reason for
  the "4 in flight" limit.
- **Speed.** It is a microcontroller, not a laptop running nmap: a fixed short
  port list is quick; a full port range would take hours and is not offered.
- **One radio.** Joining your WiFi pins the board's radio to your router's
  channel, and the DeadPixel hotspot has to move to that channel too. Phones
  connected to the hotspot can drop off for a moment when that happens; the
  phone UI reconnects on its own (it already does). The packet sniffer's
  channel sweep pauses during a check-up and resumes after, the same way a
  WiFi scan borrows the radio in monitor mode.
- **Flash.** Stage 6 (BLE) already needs a bigger app partition. The check-up
  code is small, but plan for it in the same partition change.

## Phone UI sketch

- **Settings → Network Check-up**: switch (off by default) with an ⓘ. Turning
  it on shows the permission text above; the switch stays off if the user
  cancels.
- A **Check-up** card (on the Scan tab or its own tab, decided when built):
  joined network name, "Run check-up" button, progress ("Found 14 devices ·
  checking 6 of 14"), Stop.
- **Report card**: an overall grade (A to F, from the highest open severity),
  then findings grouped by device, each with its ⓘ "explain this finding"
  card. Tap a device to nickname it or mark it "mine" (stops the "unknown"
  finding).
- A small **ACTIVE** badge in the header while a check-up runs, so it is never
  silent.
- Demo mode: the check-up runs against a made-up network (fake devices and
  open ports), so it can be shown in videos without real addresses. Nothing
  is sent while demo mode is on.

## What the first slice does (built 2026-12-09)

- **Part A** is `checkup.air`: one row per check (encryption, WPS, signal,
  channel, look-alikes), each with a severity and a `chk_*` learn.json card,
  and a grade (A nothing to fix, B low, C medium, D high, F open or WEP).
  Encryption, ciphers and WPS come from the connection itself
  (`esp_wifi_sta_get_ap_info`), so nothing is sent. Channel crowding counts
  networks on or overlapping the channel in a WiFi scan from the last 10
  minutes (otherwise "scan to compare"); 8 or more = crowded. Look-alikes
  are evil twin / rogue AP / karma alerts naming the network. On Base boards
  the sniffer can't run while joined, so those alerts come from earlier
  listening.
- **Switch**: `checkup.enable {on}`, NVS `chk_on`, off by default. The phone
  shows the warning text before switching on.
- **Permission**: `checkup.consent {ok}` for the joined network (SSID +
  router BSSID, NVS namespace `dp_chk`, max 8), `checkup.consent.clear`.
  Needs the switch on; refused in demo mode. A mesh network with several
  routers asks once per router. `checkup::allowedHere()` is the gate Part B
  must check before sending anything.
- The ACTIVE badge comes with Part B, the first thing that actually sends.

## What the second slice does (built 2026-12-09)

- **Device sweep** (`checkup.start {lan: true}`, `checkup.stop`): asks every
  address of the board's own subnet "who has this address?" with a plain ARP
  request (the board's real address as sender), one every 25 ms, then asks
  the addresses that stayed quiet once more, waiting 1.5 s after each pass.
  About 15 s for a /24. Subnets bigger than a /24 (and odd masks) are capped
  to the /24 around the board (`chk::sweepRange`, unit-tested).
- **One sender.** `net_probe.cpp` is the only file that sends on the joined
  network; it hands `etharp_request` to lwIP's own task
  (`tcpip_try_callback`) and refuses any address outside the interface's
  subnet. Only `checkup.cpp` may call it, and `checkup::update()` re-checks
  the gate (switch, permission for this network, joined, not demo) before
  every question, so switching off or leaving stops it at once. Guardrail
  check: "Network Check-up is opt-in, gated, and never attacks".
- **Answers** come back through the passive LAN watcher's existing hook: ARP
  replies are now marked (`lan::kAnswered`, chip "answered check-up") and the
  devices join the Network tab's list (32 max on Base boards).
- **ACTIVE** badge in the header while it runs (tap for its ⓘ). Events
  `checkup.progress` (every second) and `checkup.done`. The phone counts
  devices with no nickname once it is done.

## What the third slice does (built 2026-12-09)

- **Port check** (`checkup.start {lan: true, ports: true}`; the phone's
  **Check open ports** runs the device sweep first, then the ports): for
  every device in the list (up to 32 on Base boards, the board itself
  skipped), a TCP connect-and-close on the fixed list in `chk::kPorts`
  (`checkup_rules.cpp`, 17 ports, unit-tested). At most 4 connections at
  once, a new one at most every 25 ms, 800 ms for an answer. A port that
  accepts is "open"; refused or silent is not reported. Closed with a reset
  (`SO_LINGER` 0), so no half-closed connections pile up in lwIP.
- **Slice 3 sent nothing over a connection.** Slice 5 changed that: the
  board now reads the first line on FTP/SSH/Telnet and sends one fixed
  `GET / HTTP/1.0` on web ports 80/8080 (see below). Still no login and
  no other request. The
  guardrail check now allows `socket(` and `connect(` in `net_probe.cpp`
  only, forbids send/write/read calls there, needs the own-subnet check
  before `connect`, and needs `gateProblem()` before `tcpOpen` in
  `checkup::update()`.
- **Severity as built**: Telnet High; FTP, Remote Desktop, VNC, RTSP, MQTT
  Medium; port 5000 (UPnP / AirPlay), HTTP 80/8080 and DNS on a non-router
  Low; DNS on the router, SMB 445/139, SSH, HTTPS 443/8443 and printers
  Info. Each has a `chk_svc_*` card in `learn.json` with what / why / fix.
- **Results**: up to 64 open ports in RAM (`checkup.ports {from}`, 16 per
  page), one `checkup.port` event per find, cleared by the next port check
  or by leaving the network. The phone shows one card per open port, worst
  first, named after the device in the Network tab's list.

## What the fourth slice does (built 2026-12-09)

- **Grades from the port check.** Each device's letter comes from its worst
  open port with the report card's letters (`chk::gradeOf`: A ok/info, B
  low, C medium, D high); the overall letter is the worst device. A device
  with nothing open is an A and isn't listed. `checkup.summary` gives
  `{checked, complete, grade, worst, devices: [{ip, grade, worst, open}]}`;
  `checkup.done` carries `grade`, `devices_checked`, `devices_open`. A check
  that was stopped early says so (`complete: false`).
- The phone groups open ports under their device, worst device first.
- **Router port forwards (UPnP, read-only)** (`checkup.start {upnp: true}`;
  the phone's Check open ports asks for it after the ports). Only the
  router (the joined network's gateway) is asked: an SSDP M-SEARCH for an
  Internet Gateway Device straight to the router, then to the usual SSDP
  group if it stays quiet (1.5 s each; only the router's answer, pointing
  at the router, is used); a GET of its description (max 24 KB, scanned in
  pieces by `upnp::DescScanner` for WANIPConnection / WANPPPConnection and
  its controlURL); then `GetGenericPortMappingEntry` for index 0, 1, 2...
  until the router says the list ended (SOAP error 713/714), max 32.
  Parsers in `upnp_parse.*`, unit-tested on whole, cut-off and odd answers.
  Results: router finding `off` (A), `listed` / `locked` (UPnP is on, Low),
  `error` (Info); each forward `chk::forwardSev` (High for a risky service
  from the port list or file sharing, Medium for another known service,
  Low for an unknown port, Info if switched off). They count towards the
  overall letter. ~1.5 KB for the list (freed on leaving), ~2 KB more while
  it runs. `checkup.upnp {from}` (16 per page), event `checkup.forward`.
- **Guardrail**: `net_probe.cpp` may send data only in `ssdpAsk`/`httpAsk`
  (both refuse anything but the router), may read only in `ssdpRead`/
  `tcpRead`, and the only UPnP action in it is GetGenericPortMappingEntry;
  AddPortMapping, AddAnyPortMapping, DeletePortMapping and other changing
  actions are banned everywhere in the check-up.

## What the fifth slice does (built 2026-12-10)

- **Ask once by name.** Right after the sweep's second pass (`checkup.start
  {lan: true}`, phase `names`), `net_probe::namesAsk` sends ONE mDNS
  question to 224.0.0.251:5353 (PTR for `_services._dns-sd._udp.local`
  plus a fixed list of 11 usual home service types, from an ordinary port
  so devices answer straight back, RFC 6762 "legacy unicast") and ONE SSDP
  M-SEARCH (`ST: upnp:rootdevice`, MX 2) to 239.255.255.250:1900, both with
  TTL 1. The board waits 3 s; answers are picked up by `lan_watch` on their
  way in (names, service types, SSDP server strings) and the sockets are
  only emptied. `lan_parse` now also reads the service type out of a
  "which services are here?" answer.
- **Banners.** When FTP (21), SSH (22) or Telnet (23) is open, the board
  keeps the connection up to 1.5 s and only listens for the first line
  (max 96 bytes; Telnet option bytes skipped). Nothing is sent.
- **Web pages.** When 80 or 8080 is open, `net_probe::pageAsk` sends one
  fixed `GET / HTTP/1.0` (Host = the device's address, `User-Agent:
  DeadPixel-Checkup`), and reads at most 8 KB / 3 s of the answer: status,
  `Server:`, `WWW-Authenticate`, a redirect to `https://`, the page title
  and whether there is a password box. No other path, no login, no form,
  no cookie; redirects are not followed.
- **Findings** (`probe_parse.*`, pure, tests in `test/common/test_probe_parse`):
  - *Login page without HTTPS* (`chk_admin_http`, Medium): a password box,
    a login pop-up (401 + WWW-Authenticate) or a "login / sign in / admin"
    title on plain HTTP.
  - *Sends you on to HTTPS* (`chk_http_https`, Info): the plain page only
    redirects to HTTPS; lowers that port to Info.
  - *Shows its version* (`chk_banner_ver`, Info): a banner or web server
    name with a version number ("check the maker's site for updates").
  - *Looks like a camera* (`chk_camera`, Medium): a device whose name,
    announcement, maker, banner, page title or web server says camera
    (camera words and camera makers), on its RTSP port (554), or on its
    web page when it has no RTSP port and no login finding there.
  Findings can only raise a port's severity (except HTTPS-only) and count
  towards the grades. `checkup.ports` / `checkup.port` entries carry
  `text` (+ `text_kind`: banner, title, server) and `finding`.
- **Memory**: ~2.8 KB for what the open ports said (with the results,
  freed on leaving) and ~1.6 KB of reading space while the port check
  runs; without it (memory short) the check falls back to connect-and-close.
- **Guardrail**: `namesAsk` may only use the two fixed groups with TTL 1;
  `pageAsk` may only send the fixed `GET /`, on the own subnet, to port 80
  or 8080; both must come after `gateProblem()` in `checkup::update()`.

## What the sixth slice does (built 2026-12-10)

- **Unknown devices** (phone side): after a device sweep, every device in
  the Network tab's list that isn't the router and has no nickname gets a
  "not named yet" tag (ⓘ `chk_unknown`), and the check-up shows "N devices
  not named yet" (Info, not counted in the letter). Tapping a device opens
  its details with the nickname box: naming it is how you mark it as yours.
  The card's tone follows "Tone for suspicious" above.
- **Spoof hints** (receive-only, in `lan_watch` with pure rules in
  `lan_parse.*`, tests in `test/common/test_lan_parse`):
  - `lan::GatewayWatch`: the first MAC that claims the router's address in
    an ARP sender field after joining is taken as the router; any other MAC
    claiming it later raises the hint (`chk_spoof`, Medium, counts towards
    the overall letter), logs a warning and emits `lan.spoof` once per new
    claimant. Reset on joining and when the router's address changes.
  - `lan::twoAddresses`: one MAC answering ARP for two addresses within
    2 minutes (`chk_two_ips`, Info; usually an extender or mesh node).
    `lan.list` entries carry `also_ip`.
  - `checkup.summary` carries `spoof {key, sev, router_mac, other_mac,
    claims}` and `two_ips {key, sev, count}` when present.
- Nothing new is sent: both hints only read frames the LAN watcher already
  copies, so they work while just joined, not only during a check-up.

## Commands and events (draft)

| Name | Kind | What |
|---|---|---|
| `checkup.enable {on}` | command | Turn the mode on/off (NVS key `chk_on`, namespace `deadpixel`). |
| `checkup.consent {ok}` | command | Record "I own / may test this network" for the joined network (NVS namespace `dp_chk`, keyed by SSID + router BSSID, max 8). |
| `checkup.start {air, lan}` | command | Run Part A, Part B or both. Refused unless enabled, joined, and consented for this network. |
| `checkup.stop` | command | Stop now. |
| `checkup.status` | command | Mode, consent, running or not, last result summary. |
| `checkup.progress` | event | Phase, hosts found, hosts checked. |
| `checkup.host` | event | One device (IP, MAC, maker, name, type guess, open ports). |
| `checkup.finding` | event | One finding (severity, device, learn.json key). |
| `checkup.done` | event | Summary and grade. |

Code would live in `src/core/recon/checkup.*` (with a small `net_probe.*`
helper for the ARP sweep and connect checks), on top of the Stage 7 station
code. Explanations go in `data/learn.json` under `chk.*` keys so the website
can reuse them.

## Follow-ups outside the firmware

- **Website**: update `docs/responsible-use.html` to say that DeadPixel is
  passive by default, that the Network Check-up is the one active,
  opt-in exception, and that it is only for networks you own or may test.
  Add a docs page for the check-up itself, and say "passive by default"
  (not "only listens") anywhere the site describes the whole device.
- **README**: the "Passive by design" section gets the same one-line
  exception once the feature ships.
- **Learn content**: one `learn.json` entry per port and per finding, plus a
  short "what is a port?" explainer. Good material for a guided lab ("find
  every device on your network and name it").

## When and in what order

It depends on Stage 7 (joining a network) and works best with Stage 8
(history, so "new since last time" works, and the report can be saved).
It is **not** part of the v1.0 scope, to protect the v1.0 date; it can start
any time after Stage 7 lands. A sensible build order, each a small PR:

1. Part A report card (passive, uses data DeadPixel already has).
2. Settings switch + per-network consent + ACTIVE badge (no scanning yet).
3. Device inventory (ARP sweep + mDNS/SSDP), "unknown device" findings.
4. Port check + risky-service findings + explain cards.
5. UPnP read-only port-forward list, admin-page and camera findings.
6. Demo-mode fake network; website and README updates.
