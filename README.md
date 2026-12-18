<p align="center">
  <img src="docs/brand/deadpixel-wordmark-stacked.svg" alt="DeadPixel" width="220">
</p>

# DeadPixel firmware

Free, open firmware that turns an inexpensive ESP32 board into a **pocket WiFi and Bluetooth watchdog that teaches**. You drive it from your phone.

- **Passive by default.** It listens. The only things that send are opt-in.
- **Catches attacks.** Monitor mode alerts your phone to deauth floods, evil twins, rogue access points and trackers that stay with you.
- **Explains everything.** An ⓘ on every field, and an "explain this finding" card on every alert.

Website, docs and web flasher: **https://deadpixelsc.tools**

## Builds

| Build | Board | Screen |
|---|---|---|
| `headless` | ESP32-WROOM-32 DevKit | None: your phone is the whole app |
| `devkit-oled` | DevKit + 0.96" SSD1306 OLED | Small status screen |
| `cyd28` | 2.8" "Cheap Yellow Display" (ESP32-2432S028) | Touchscreen app |

All three run the same tools. Build steps: [CONTRIBUTING.md](CONTRIBUTING.md#building).

## Status

**Heading for v1.0**, the first public release. Working on real boards and checked from a phone:

| Area | What works |
|---|---|
| WiFi | Passive scan (active opt-in), maker lookup, channel chart, packet monitor, device map, hidden names, beacon inspector, nicknames, Hunt |
| Monitor mode | Deauth flood, evil twin, rogue AP, hotspot clone, karma, tracker and "your router changed" alerts |
| Bluetooth | Passive BLE scan, tracker detection |
| Your network | Join it, listen-only device list, opt-in Network Check-up |
| Extras | Demo mode, ⓘ help, OLED and CYD screens |

**Coming in v1.0:** saved history and export. **Later:** guided labs, packet anatomy. See [`docs/roadmap.md`](docs/roadmap.md).

## Use it from your phone

1. Flash the firmware **and** the phone app files ([CONTRIBUTING.md](CONTRIBUTING.md#building)).
2. Join WiFi **`DeadPixel-XXXX`**, password **`deadpixel`**. "No internet" is normal: stay connected.
3. Open **http://192.168.4.1** (or http://deadpixel.local while the board isn't joined to a network).
4. **Set your own password.** The board stays **locked** until you do: the only screen is "Set your own password" (8-63 characters). It restarts; join again with the new one. It survives firmware updates.
5. Optional: add it to your home screen (Safari: Share → Add to Home Screen. Chrome: ⋮ → Add to Home screen).

**Why locked?** `deadpixel` is in this README, so anyone nearby could join. While it's still set, the board refuses everything except setting a new password: no scans, no Monitor, no Bluetooth, no joining your WiFi, no Check-up, no history or exports.

**Do step 4 at home**, not somewhere crowded: until you do, anyone nearby with the public password could set it first or record you setting it.

**Forgot the password?** While the board is running, hold **BOOT** for 5 s (a phone can't reset it). The light blinks fast, then it restarts with `deadpixel`, locked again. (Holding BOOT while plugging in starts flashing mode instead.) The password is never logged.

**Keep your hotspot password private.** Anyone who has it can use the board, including rejoining your saved WiFi and running a Check-up from it (they never see the WiFi password). The board only rejoins the router it was saved with, which makes a look-alike router harder to use, not impossible.

**What the board stores.** Your WiFi password is saved **unencrypted** in the board's flash (flash encryption is planned for v1.1). History also keeps strangers' data: nearby MAC addresses, the network names their phones asked for, Bluetooth addresses and times. USB and BOOT are trusted: anyone holding the board controls it. Details: [SECURITY.md](SECURITY.md).

**No internet needed.** Every file comes from the board. The home-screen icon still needs the board's WiFi to open: offline web apps need HTTPS, which a board on its own hotspot can't offer.

## Passive by design

Never in this codebase, and PRs that add them won't be accepted:

- deauth / disassociation transmission, or any jamming
- evil-twin access points or password-capturing captive portals
- WPA handshake or PMKID capture

### What sends, and when

| Feature | Sends? | Details |
|---|---|---|
| WiFi scan (default) | No | Listens for beacons on each channel |
| Active scan | Yes, opt-in | Normal probe requests ("which networks are here?"). Tick **Active scan**, or `wifi.scan {"passive": false}` |
| Packet monitor, Devices, Hunt, monitor mode | No | Promiscuous mode only receives. Hops channels with short passive scans so your phone stays connected |
| Bluetooth scan | No | NimBLE built observer-only. Never connects or pairs |
| Joining a network + device list | No | Reads what devices already announce (ARP, DHCP, mDNS, SSDP, NetBIOS) |
| Network Check-up: over the air | No | Grades encryption, WPS, signal, crowding, look-alikes |
| Network Check-up: find devices, check ports | **Yes, opt-in** | See below |
| Demo mode | No | The radio doesn't even listen. Fake frames live in RAM only |

### Network Check-up (the one active exception)

Off until you switch on **Settings → Network Check-up**, and each network needs its own "I own this network or have permission to test it" tick. An **ACTIVE** badge shows while it runs. It stays on the board's own subnet (max /24).

- **Find every device:** ARP "who has this address?" to each address, 25 ms apart. Then one mDNS and one SSDP name question.
- **Check open ports:** connects to 17 fixed ports per device (max 4 at once) and closes at once. Reads the first line from FTP/SSH/Telnet. Sends one fixed `GET /` to web ports to spot login pages, cameras and versions.
- **Router port forwards:** asks the router (only the router) for its UPnP forwards. Read-only.

It never guesses passwords, exploits anything, changes settings or intercepts traffic. Only use it on networks you own or have written permission to test. Spec: [`docs/network-checkup.md`](docs/network-checkup.md).

### Demo mode

Real scan lists show nearby network names and addresses, which can reveal where a video was filmed. **Settings → Demo mode** swaps in a made-up neighbourhood with staged attacks, so every view and alert still runs. A **DEMO** badge stays on screen. Your real nicknames, trusted networks and log are hidden. It survives a reboot.

### Learning layer

Every ⓘ text lives in [`data/learn.json`](data/learn.json), shared with the website.

## Responsible use

For learning, for watching networks you own, and for **authorized** work with written permission. Even listening can be regulated where you live. You're responsible for following the law and your scope. No warranty (see [LICENSE](LICENSE)).

## Docs

- [`docs/start-here.md`](docs/start-here.md): project overview
- [`docs/handoff.md`](docs/handoff.md): full build spec and stages
- [`docs/roadmap.md`](docs/roadmap.md): milestones to v1.0
- [`docs/boards.md`](docs/boards.md): boards and tiers
- [`docs/branding.md`](docs/branding.md): brand and logo guide

## Contributing and security

See [CONTRIBUTING.md](CONTRIBUTING.md). Report vulnerabilities privately as described in [SECURITY.md](SECURITY.md).

**Found a bug?** Fill in the bug report at [deadpixelsc.tools/docs/bugs.html](https://deadpixelsc.tools/docs/bugs.html) and email it to hello@deadpixelsc.tools (or open an issue: the same template is there). Blur real network names and MAC addresses first, or use Demo mode.

## Third-party components

| Component | License | Used for |
|---|---|---|
| [ESPAsyncWebServer](https://github.com/ESP32Async/ESPAsyncWebServer) and [AsyncTCP](https://github.com/ESP32Async/AsyncTCP) | LGPL-3.0 | web server and WebSocket |
| [ArduinoJson](https://arduinojson.org/) | MIT | JSON protocol |
| [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino) | Apache-2.0 | Bluetooth Low Energy scanning (built listen-only) |
| [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) | FreeBSD, with MIT parts | CYD screen driver (cyd28 build only) |
| [U8g2](https://github.com/olikraus/u8g2) | BSD-2-Clause (fonts: see its license file) | 0.96" OLED driver + fonts (devkit-oled build only) |
| [XPT2046_Touchscreen](https://github.com/PaulStoffregen/XPT2046_Touchscreen) | MIT | CYD touch controller (cyd28 build only) |
| [Orbitron](https://github.com/theleagueof/orbitron) font (`data/fonts/`) | SIL Open Font License 1.1 (`data/fonts/OFL.txt`) | headings in the phone UI, and the CYD screen (as anti-aliased bitmaps in `src/frontend/screen/fonts.h`, made by `tools/gen_vlw.py`) |
| IEEE OUI registry (`data/oui.bin`, built by `tools/gen_oui.py` from the public [MA-L list](https://standards-oui.ieee.org/oui/oui.csv)) | public registry data | MAC address → manufacturer |

PlatformIO downloads the libraries at build time; the font files and vendor list ship in the repo.

## License

- **Firmware source code:** [GNU GPL v3.0](LICENSE). You can use, study, change and share it; if you distribute a modified version, you must share its source under the same license.
- **Documentation** (`docs/*.md`): [CC BY-SA 4.0](docs/LICENSE).
- **The DeadPixel name and logo** (`docs/brand/`) are **not** covered by either license. They are reserved; see [TRADEMARKS.md](TRADEMARKS.md). Forks are welcome but must use their own name and logo.
