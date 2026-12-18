# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
#
# Packs one board's build into the single file the web flasher writes at 0x0.
#
#   pio run -e headless && pio run -e headless -t buildfs
#   python tools/make_release.py headless
#
# Output in dist/:
#   deadpixel-<env>-merged.bin   bootloader + partition table + boot_app0 +
#                                app + phone UI (LittleFS), flash at 0x0
#   SHA256SUMS.txt               checksums of every file in dist/
#
# Why the LittleFS image matters: the phone app lives there (see
# partitions.csv). A merged image without it boots, starts the hotspot and
# then serves nothing.
#
# The script also refuses to pack a build that still carries a build
# machine's home folder (see tools/clean_paths.py), so a published .bin
# can't leak a user name.

import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# Offsets of the fixed parts for the ESP32 (Arduino core 2.x / ESP-IDF 4.4).
BOOTLOADER = 0x1000
PARTITIONS = 0x8000
FLASH_ARGS = ["--flash_mode", "dio", "--flash_freq", "40m", "--flash_size", "4MB"]

# Text that must never appear in a published image: a Windows user folder,
# and this machine's own project and PlatformIO folders. (Espressif's
# precompiled libraries carry their own CI's paths; those are not ours.)
def forbidden(core):
    found = [rb"C:\\Users\\", rb"C:/Users/"]
    for folder in (ROOT, core):
        for variant in {str(folder), str(folder).replace("\\", "/")}:
            found.append(re.escape(variant.encode()))
    return found


def partition_offset(names):
    """Offset of the first partition in partitions.csv whose name matches."""
    for line in (ROOT / "partitions.csv").read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        cols = [c.strip() for c in line.split(",")]
        if cols[0] in names:
            return int(cols[3], 0)
    sys.exit(f"partitions.csv has no partition named {names}")


def core_dir():
    return Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))


def boot_app0():
    path = core_dir() / "packages" / "framework-arduinoespressif32" / "tools" / "partitions" / "boot_app0.bin"
    if not path.exists():
        sys.exit(f"missing {path}: build the env with PlatformIO first")
    return path


def need(path):
    if not path.exists():
        sys.exit(f"missing {path}: run `pio run -e <env>` and `pio run -e <env> -t buildfs` first")
    return path


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: python tools/make_release.py <env>   (e.g. headless)")
    env = sys.argv[1]
    build = ROOT / ".pio" / "build" / env
    parts = [
        (BOOTLOADER, need(build / "bootloader.bin")),
        (PARTITIONS, need(build / "partitions.bin")),
        (partition_offset({"otadata"}), boot_app0()),
        (partition_offset({"app0"}), need(build / "firmware.bin")),
        (partition_offset({"spiffs", "littlefs"}), need(build / "littlefs.bin")),
    ]

    dist = ROOT / "dist"
    dist.mkdir(exist_ok=True)
    out = dist / f"deadpixel-{env}-merged.bin"
    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32", "merge_bin", "-o", str(out), *FLASH_ARGS]
    for offset, path in parts:
        cmd += [hex(offset), str(path)]
    subprocess.run(cmd, check=True)

    data = out.read_bytes()
    for pattern in forbidden(core_dir()):
        if re.search(pattern, data):
            out.unlink()
            (dist / "SHA256SUMS.txt").unlink(missing_ok=True)
            sys.exit("refusing to publish: the image contains a build-machine path "
                     "(see tools/clean_paths.py)")

    sums = [f"{hashlib.sha256(f.read_bytes()).hexdigest()}  {f.name}"
            for f in sorted(dist.iterdir()) if f.is_file() and f.name != "SHA256SUMS.txt"]
    (dist / "SHA256SUMS.txt").write_text("\n".join(sums) + "\n")
    print(f"{out.relative_to(ROOT)}: {len(data):,} bytes, flash at 0x0")
    for line in sums:
        print(line)


if __name__ == "__main__":
    main()
