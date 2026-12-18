#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
"""Make the CYD screen's smooth fonts (Orbitron) as C arrays.

TFT_eSPI draws anti-aliased "smooth fonts" from VLW files (the format
Processing's font tool writes). This script writes them straight from the
Orbitron fonts the phone UI already ships (data/fonts/*.woff2, SIL Open Font
License), so no extra tool or download is needed, and keeps them in flash as
C arrays (src/frontend/screen/fonts.h) rather than in LittleFS: no uploadfs
step, and nothing loaded into RAM but a small glyph table.

Only space to underscore (0x20-0x5F) is included: Orbitron is drawn in
capitals on the screen (callers upper-case their text), which keeps the
arrays small.

Needs Pillow and fontTools (with brotli for WOFF2):
    pip install pillow fonttools brotli
    python tools/gen_vlw.py
"""

import io
import os
import struct

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "src", "frontend", "screen", "fonts.h")

# name, weight, size in px (em)
FONTS = [
    ("kOrbS", 600, 12),  # tabs, chips, buttons, labels
    ("kOrbM", 800, 15),  # titles, list headers, wordmark
    ("kOrbL", 800, 24),  # big numbers (Home tiles, Hunt)
]
CHARS = [chr(c) for c in range(0x20, 0x60)]


def ttf_bytes(weight):
    f = TTFont(os.path.join(ROOT, "data", "fonts", f"orbitron-{weight}.woff2"))
    f.flavor = None
    buf = io.BytesIO()
    f.save(buf)
    buf.seek(0)
    return buf


def vlw(weight, size):
    font = ImageFont.truetype(ttf_bytes(weight), size)
    glyphs, bitmaps = [], []
    for ch in CHARS:
        adv = round(font.getlength(ch))
        x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")  # relative to the baseline
        w, h = max(0, x1 - x0), max(0, y1 - y0)
        if ch == " " or w == 0 or h == 0:
            glyphs.append((ord(ch), 0, 0, adv, 0, 0))
            continue
        img = Image.new("L", (w, h), 0)
        ImageDraw.Draw(img).text((-x0, -y0), ch, font=font, fill=255, anchor="ls")
        glyphs.append((ord(ch), h, w, adv, -y0, x0))  # dY = top above the baseline
        bitmaps.append(img.tobytes())
    ascent = -font.getbbox("D", anchor="ls")[1]
    descent = max(1, font.getbbox("_", anchor="ls")[3])
    out = struct.pack(">6i", len(glyphs), 11, size, 0, ascent, descent)
    for g in glyphs:
        out += struct.pack(">7i", *g, 0)
    for b in bitmaps:
        out += b
    return out


def main():
    lines = [
        "// SPDX-License-Identifier: OFL-1.1",
        "// fonts.h: Orbitron smooth fonts for the CYD screen, made by",
        "// tools/gen_vlw.py from data/fonts/orbitron-*.woff2. Do not edit.",
        "// Orbitron (C) The Orbitron Project Authors, SIL Open Font License 1.1",
        "// (data/fonts/OFL.txt). Characters 0x20-0x5F only: draw in capitals.",
        "#pragma once",
        "#include <stdint.h>",
        "",
    ]
    for name, weight, size in FONTS:
        data = vlw(weight, size)
        lines.append(f"// Orbitron {weight}, {size} px: {len(data)} bytes")
        lines.append(f"static const uint8_t {name}[] = {{")
        for i in range(0, len(data), 24):
            lines.append("  " + ",".join(f"0x{b:02x}" for b in data[i:i + 24]) + ",")
        lines.append("};")
        lines.append("")
        print(f"{name}: Orbitron {weight} {size}px, {len(data)} bytes")
    with open(OUT, "w", newline="\n") as f:
        f.write("\n".join(lines))


if __name__ == "__main__":
    main()
