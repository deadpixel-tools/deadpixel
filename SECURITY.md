# Security policy

## Reporting a vulnerability

Please **do not** open a public issue for security problems.

Email **security@deadpixelsc.tools**. Only the maintainers read this address.

Once the repository is public, you can also report privately through GitHub: go to the **Security** tab and click **Report a vulnerability**.

Please include what you found, the firmware version or commit, the board (headless DevKit or CYD), and steps to reproduce.

## What to expect

This is a volunteer project. We aim to acknowledge reports within 7 days, agree on a fix and disclosure timeline with you, and credit you in the release notes unless you'd rather stay anonymous.

## Scope

In scope: the DeadPixel firmware, its on-device web UI and control protocol, and the official web flasher at deadpixelsc.tools.

Out of scope: reports that DeadPixel lacks offensive features (that is intentional), and issues in third-party hardware or the ESP32 SDK itself (please report those upstream).

## How the board is protected

| Who | What they can do |
|---|---|
| Phone on the hotspot, **default password** (`deadpixel`) | Only set a new hotspot password. Every other command, export and saved file is refused, and only telemetry events are sent. |
| Phone on the hotspot, **your own password** | Everything. |
| Anything on a network the board joined | Nothing: the web server closes those connections. |
| **USB serial console** and the **CYD touchscreen** | Everything, even while locked. Reaching them means holding the board, and anyone holding it can also press BOOT or reflash it. |

**Resetting the hotspot password needs the board in hand.** Hold BOOT for 5 s (or use the USB console). Phones can't reset it, even with your own password, so a guest you let on can't put the board back on the public default.

**Set your password at home.** Until you set your own, the hotspot runs on the public `deadpixel` password, and two things follow:

- **First come, first served.** Any phone that joins can set the password, so a stranger nearby could get there before you. If that happens, hold BOOT 5 s and try again somewhere quieter.
- **The new password crosses a public link.** WPA2 with a known password only stops people who weren't listening when your phone joined. Someone recording that moment can decrypt the traffic, including the new password you type.

Both only matter during setup and after a BOOT reset. So set it at home, not in a crowded place. A random per-board password, handed over by USB, is a v1.1 idea that would remove both.

**Your saved WiFi.** Anyone with your hotspot password can make the board rejoin your saved network and run a Check-up there, without ever seeing its password. So keep the hotspot password private. To make it harder to point the saved password at a look-alike router, the board only rejoins the router (BSSID) it was saved with, and ignores any router or channel a phone names. That makes handshake capture harder, not impossible: a BSSID is a MAC address, and a fake router that copies it can still try to collect enough of the handshake to guess the password offline. A long WiFi password (or WPA3) is what really protects you there. Networks saved by older firmware record their router on the next successful join. If you swap routers, type the WiFi password again.

Boards updated from firmware that saved a random per-board password keep that password (they are not locked).

**Other web pages can't use the board.** A phone on the hotspot often keeps mobile data, so a site it has open could try to reach 192.168.4.1. The board refuses:

| Trick | How it's stopped |
|---|---|
| A site opens the live link (`/ws`) | Its `Origin` isn't `http://192.168.4.1` or `http://deadpixel.local` |
| DNS rebinding (a site's name switched to 192.168.4.1) | Its `Host` isn't the board's address or `deadpixel.local` |
| Anything else on `/ws` or exports (`/x/`) | Needs the page token from `/t`, which other sites can't read |

The token is random and new at every power-up. Tools that send no `Origin`/`Host` are allowed (browsers always send both) but still need the token.

**Saved data** only leaves through the exports (`/x/`, page token needed); the raw files under `/d/` are never served. In the Wigle CSV, names that start with `=`, `+`, `-`, `@` or a tab get a `'` in front so spreadsheets don't run them as formulas.

**What history keeps.** Saved history (`/d/h/`, one file per power-up, max 384 KB or 32 sessions) holds more than your own gear: the MAC addresses of nearby phones and laptops, the network names their phones asked for (probe requests, which can reveal where someone has been), Bluetooth addresses, and first/last-seen times. Anyone who can unlock the board can export it. Clear it in **Settings → Saved data → Clear history** before lending or selling the board. Shorter, automatic retention is planned.

**Known limits:**

| Limit | What it means | Plan |
|---|---|---|
| Plain `http://` | The web UI is protected only by the hotspot's WPA2, so its safety rests on your hotspot password. | — |
| Setup runs on a public password | Until you set your own, anyone nearby can race you to set it, or record the setup and read it. See "Set your password at home". | Random per-board password, v1.1 idea |
| BSSID pin is a MAC filter | A fake router that copies your router's address can still try for the handshake when the board rejoins. | Keep a long WiFi password |
| **Saved WiFi password is not encrypted** | It sits in the board's flash (NVS) as plain text. Anyone who takes the board and reads its flash over USB can get it. Never returned to the phone or logged. | Flash encryption, v1.1 |
| USB and BOOT are trusted | Whoever holds the board controls it: the serial console runs every command, BOOT resets the hotspot password, and USB can reflash or read it. | By design |
| History keeps strangers' data | See "What history keeps" above. | Shorter retention later |
| Check-up talks to devices | The port check opens TCP connections and sends one fixed `GET /` to web ports. Only after you switch it on and tick "I own this network". | By design |

## Supported versions

Before v1.0, only the latest release and `main` receive fixes.
