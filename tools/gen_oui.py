#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
"""Build data/oui.bin (MAC vendor lookup) from the IEEE's public OUI list.

Usage:
    1. Download the IEEE MA-L registry as CSV:
         https://standards-oui.ieee.org/oui/oui.csv
    2. python tools/gen_oui.py path/to/oui.csv data/oui.bin

The output format is documented in src/core/recon/oui.h. Names are shortened
(corporate suffixes dropped, max 23 chars) to keep the file small; the board
binary-searches it straight from LittleFS.
"""

import csv
import re
import struct
import sys

NAME_MAX = 23  # OUI_NAME_MAX - 1 for the terminating NUL

# Trailing bits of company names that add length but not meaning.
SUFFIXES = re.compile(
    r"[\s,\.]*\b(co\.?,?\s*ltd|company limited|co\.?|ltd|limited|inc|incorporated|"
    r"corp|corporation|llc|l\.l\.c|gmbh|ag|s\.?a|s\.?a\.?s|srl|s\.r\.l|b\.?v|n\.?v|"
    r"pty|plc|oy|ab|as|a/s|kk|k\.k|spa|s\.p\.a|technology|technologies|"
    r"electronics?|communications?|international|group|holdings?)\b\.?$",
    re.IGNORECASE,
)


def shorten(name: str) -> str:
    name = " ".join(name.split())
    prev = None
    while prev != name:  # peel suffixes repeatedly ("Foo Technology Co., Ltd.")
        prev = name
        name = SUFFIXES.sub("", name).strip(" ,.-")
    if not name:
        name = prev
    return name[:NAME_MAX].rstrip()


def main(src: str, dst: str) -> None:
    entries = {}
    with open(src, newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            assignment = row.get("Assignment", "").strip()
            org = row.get("Organization Name", "").strip()
            if len(assignment) != 6 or not org:
                continue
            entries[int(assignment, 16)] = shorten(org)

    names_blob = bytearray()
    name_offsets = {}
    records = bytearray()
    for key in sorted(entries):
        name = entries[key]
        if name not in name_offsets:
            name_offsets[name] = len(names_blob)
            names_blob += name.encode("utf-8", "replace")[:NAME_MAX] + b"\0"
        off = name_offsets[name]
        records += key.to_bytes(3, "big") + off.to_bytes(3, "little")

    header_size = 12
    names_offset = header_size + len(records)
    with open(dst, "wb") as f:
        f.write(b"OUI1")
        f.write(struct.pack("<II", len(entries), names_offset))
        f.write(records)
        f.write(names_blob)

    print(f"{len(entries)} OUIs, {len(name_offsets)} vendor names, "
          f"{names_offset + len(names_blob)} bytes -> {dst}")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
