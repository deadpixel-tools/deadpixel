# Contributing to DeadPixel

Thanks for your interest. DeadPixel is a spare-time project in an early stage, so please be patient with review times.

## Ground rules

- **Passive only.** Contributions that transmit attacks (deauth, jamming, evil-twin or captive portals, handshake/PMKID capture) will be closed, however they are packaged. Defensive detection of those attacks is very welcome.
- **No copied code from incompatible licenses.** Only contribute code you wrote, or code under a GPL-3.0-compatible license with its notice kept. Never copy from proprietary firmware.
- **Both targets must build.** Every change must compile for both the `headless` and `cyd28` PlatformIO environments. CI checks this.
- Be kind. Assume good faith, and keep discussion about the work.

## How to contribute

1. Open an issue first for anything larger than a small fix, so we can agree on the approach.
2. Fork the repo and create a branch from `main`.
3. Keep changes focused. One feature or fix per pull request.
4. Update docs and `CHANGELOG.md` (under "Unreleased") when behaviour changes.
5. Open a pull request describing what changed and how you tested it on real hardware.

## Licensing of contributions

By submitting a contribution you agree that it is licensed under the GPL-3.0 (code) or CC BY-SA 4.0 (documentation), the same as the rest of the project. You keep your copyright.

## Building

Install [PlatformIO](https://platformio.org/) (the VS Code extension is easiest) and open this folder. From a terminal:

```sh
pio run -e headless                 # build for the ESP32 DevKit
pio run -e cyd28                    # build for the 2.8" CYD
pio run -e headless -t upload       # flash the firmware to a connected DevKit
pio run -e headless -t uploadfs     # flash the phone UI (the data/ folder)
pio device monitor                  # serial log at 115200 baud
```

In VS Code you can use the PlatformIO toolbar instead: pick the environment, then Build, Upload and Serial Monitor. The UI upload is in the PlatformIO sidebar under the environment's **Platform → Upload Filesystem Image**.

The firmware and the UI are flashed separately. After changing anything in `data/`, run the filesystem upload again; after changing `src/`, run the normal upload. File names in `data/` must be 31 characters or shorter (a LittleFS limit).

On Windows, CP2102-based boards may need the [Silicon Labs CP210x VCP driver](https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers) if no COM port appears. If no device appears at all, try another USB cable: many are charge-only.

Source layout (see `docs/handoff.md`):

| Folder | What lives there |
|---|---|
| `src/core/` | recon engine, command/event bus, protocol, storage, config |
| `src/transport/` | web server + WebSocket (and later BLE) |
| `src/frontend/` | views: CYD screen (`screen/`, CYD only) |
| `data/` | the phone web UI: HTML, JS, fonts, logo (flashed to LittleFS) |
| `src/hal/` | board differences: pins, status LED, storage, display |

### Updating the vendor list

`data/oui.bin` (MAC address → manufacturer) is generated from the IEEE's public registry. To refresh it:

```sh
# download https://standards-oui.ieee.org/oui/oui.csv (about 4 MB), then:
python tools/gen_oui.py path/to/oui.csv data/oui.bin
```

Don't commit `oui.csv` itself, only the generated `oui.bin`. Then upload the filesystem image again.

### Explanations (learning layer)

Every field shown in the phone app needs an ⓘ explanation. Add an entry to `data/learn.json` (`title`, `what`, `why`; plain English, two or three sentences) and point the UI at it with `data-learn="key"`. The website reuses the same file, so keep it accurate and neutral.

New source files start with `// SPDX-License-Identifier: GPL-3.0-or-later`.
