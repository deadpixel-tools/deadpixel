#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build docs/ui-kit/tokens.css from docs/ui-kit/tokens.json.

tokens.json is the one source for every DeadPixel color, font, size, radius
and glow (phone UI, website, social posts). Edit the JSON, then run:

    python tools/gen_ui_tokens.py          # writes tokens.css
    python tools/gen_ui_tokens.py --check  # also prints contrast per theme

The CSS keeps the variable names the phone UI already uses (--bg-deep,
--magenta, --cyan-rgb, --radius, --font-display ...), so the firmware can
switch to it without renaming anything.
"""
import json, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
KIT = os.path.join(HERE, "..", "docs", "ui-kit")
RGB = ["bg-deep", "magenta", "cyan", "purple", "orange"]  # glows use rgba(var(--x-rgb), a)


def load():
    with open(os.path.join(KIT, "tokens.json"), encoding="utf-8") as f:
        return json.load(f)


def resolve(tokens, themes, name, theme):
    v = tokens[name]
    if isinstance(v, str):
        v = {themes[0]: v}
    v = v.get(theme, v[themes[0]])
    return resolve(tokens, themes, v[1:-1], theme) if v.startswith("{") else v


def triplet(h):
    h = h.lstrip("#")
    return "%d,%d,%d" % (int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16))


def css(d):
    themes = [t["id"] for t in d["color"]["themes"]]
    colors = {t["name"]: t["value"] for t in d["color"]["tokens"]}
    shadows = {t["name"]: t["value"] for t in d.get("shadow", {}).get("tokens", [])}
    out = ["/* DeadPixel UI kit — generated from tokens.json */",
           "/* Do not edit by hand: change docs/ui-kit/tokens.json and run tools/gen_ui_tokens.py */"]
    for i, th in enumerate(themes):
        sel = ':root, [data-theme="%s"]' % th if i == 0 else '[data-theme="%s"]' % th
        lines = []
        for n, v in colors.items():
            raw = v if isinstance(v, str) else v.get(th)
            if i > 0 and raw is None:
                continue  # inherits the first theme
            if raw is not None and raw.startswith("{"):
                lines.append("--%s: var(--%s);" % (n, raw[1:-1]))
            else:
                lines.append("--%s: %s;" % (n, resolve(colors, themes, n, th)))
        for n in RGB:
            short = "bg" if n == "bg-deep" else n
            lines.append("--%s-rgb: %s;" % (short, triplet(resolve(colors, themes, n, th))))
        for n, v in shadows.items():
            val = v if isinstance(v, str) else v.get(th)
            if val is not None and (i == 0 or not isinstance(v, str)):
                lines.append("--%s: %s;" % (n, val))
        out.append("%s {\n  %s\n}" % (sel, "\n  ".join(lines)))
    root = []
    for fam in ("spacing", "radius"):
        for t in d.get(fam, {}).get("tokens", []):
            root.append("--%s: %s;" % (t["name"], t["value"]))
    for k, v in d["type"]["families"].items():
        root.append("--font-%s: %s;" % (k, v))
    root.append("--radius: var(--radius-card); /* name used by the phone UI */")
    out.append(":root {\n  %s\n}" % "\n  ".join(root))
    for g in d["type"]["groups"]:
        for s in g["styles"]:
            p = ["font-family: var(--font-%s)" % s.get("family", g["family"]),
                 "font-size: %s" % s["fontSize"], "line-height: %s" % s["lineHeight"],
                 "font-weight: %s" % s["fontWeight"]]
            if s.get("letterSpacing"):
                p.append("letter-spacing: %s" % s["letterSpacing"])
            out.append(".%s { %s; }" % (s["name"], "; ".join(p)))
    # Font files live in a different folder for each consumer, so @font-face
    # is declared by the page (see README "Fonts").
    return "\n".join(out) + "\n"


def lum(h):
    c = [int(h.lstrip("#")[i:i + 2], 16) / 255 for i in (0, 2, 4)]
    c = [x / 12.92 if x <= 0.03928 else ((x + 0.055) / 1.055) ** 2.4 for x in c]
    return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]


def ratio(a, b):
    a, b = lum(a), lum(b)
    return (max(a, b) + 0.05) / (min(a, b) + 0.05)


PAIRS = [("text", "bg-deep", 4.5), ("text", "bg-raised", 4.5), ("text-dim", "bg-deep", 4.5),
         ("text-dim", "bg-raised", 4.5), ("cyan", "bg-raised", 4.5), ("pink", "bg-deep", 4.5),
         ("orange", "bg-raised", 4.5), ("magenta", "bg-raised", 3), ("on-accent", "magenta", 4.5)]


def check(d):
    themes = [t["id"] for t in d["color"]["themes"]]
    colors = {t["name"]: t["value"] for t in d["color"]["tokens"]}
    bad = 0
    for th in themes:
        row = []
        for a, b, need in PAIRS:
            r = ratio(resolve(colors, themes, a, th), resolve(colors, themes, b, th))
            flag = "" if r >= need else " LOW"
            bad += 1 if flag else 0
            row.append("%s/%s %.1f%s" % (a, b, r, flag))
        print("%-10s %s" % (th, " | ".join(row)))
    print("%d pair(s) below target (see usage notes in tokens.json)" % bad)


if __name__ == "__main__":
    d = load()
    with open(os.path.join(KIT, "tokens.css"), "w", encoding="utf-8", newline="\n") as f:
        f.write(css(d))
    print("wrote docs/ui-kit/tokens.css")
    if "--check" in sys.argv:
        check(d)
