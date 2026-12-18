# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
"""PlatformIO pre-script: pack the phone UI with its text files gzipped.

The LittleFS image is built from a copy of data/ in the build folder
(.pio/build/<env>/data-gz) instead of data/ itself. In the copy, the text
files the browser downloads (.html .js .json .css .svg) are stored ONLY as
name.gz; everything else is copied unchanged. The web server
(ESPAsyncWebServer's serveStatic) answers a request for /app.js with
/app.js.gz and a "Content-Encoding: gzip" header, and every phone browser
unpacks it. The page is about 4x smaller on the air, which matters because
the hotspot shares one radio with the sniffer and Bluetooth (see
src/core/radio.h).

One file for the page: in the copy, index.html gets app.js, the two fonts
and the SVG images written into it (bundle()). A phone browser otherwise
opens up to six connections at once for the page's files, and each one
holds 8-12 KB of the board's RAM while it sends (TCP buffers, the file,
the response). On 2026-12-04 a phone-style load of six files at once ran
the board out of memory and it rebooted (crash dump: operator new failing
inside the web server library). Bundled, the page is one download; the
icons, manifest and learn.json follow one or two at a time.

Never compressed: oui.bin (the firmware reads it itself, by binary search),
fonts and images (already compressed), the font licence (kept readable).
data/ in the repository stays plain text, so it is still easy to edit and
review.
"""
import base64
import gzip
import os
import re
import shutil

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

GZIP = {".html", ".js", ".json", ".css", ".svg"}
KEEP_PLAIN = {"oui.bin"}


def data_uri(path: str, mime: str) -> str:
    with open(path, "rb") as f:
        return f"data:{mime};base64," + base64.b64encode(f.read()).decode("ascii")


def bundle(src: str, html: bytes) -> bytes:
    """index.html with app.js, fonts and SVGs inlined (see the top)."""
    page = html.decode("utf-8")

    def font(m: re.Match) -> str:
        return 'url("' + data_uri(os.path.join(src, "fonts", m.group(1)), "font/woff2") + '")'

    page, n_fonts = re.subn(r'url\("/fonts/([a-z0-9-]+\.woff2)"\)', font, page)

    def svg(m: re.Match) -> str:
        return m.group(1) + '="' + data_uri(os.path.join(src, "img", m.group(2)), "image/svg+xml") + '"'

    page, n_svgs = re.subn(r'(src|href)="/img/([a-z0-9-]+\.svg)"', svg, page)
    with open(os.path.join(src, "app.js"), encoding="utf-8") as f:
        js = f.read().replace("</script", r"<\/script")
    tag = re.search(r'<script src="/app\.js"[^\n]*?</script>', page)
    if not tag or n_fonts != 2 or n_svgs < 2:
        raise SystemExit(f"gzip_ui: index.html no longer matches the bundler (fonts {n_fonts}, svgs {n_svgs}, app.js {bool(tag)})")
    page = page[: tag.start()] + "<script>\n" + js + "\n</script>" + page[tag.end():]
    return page.encode("utf-8")


def stage(src: str, dst: str) -> tuple[int, int]:
    if os.path.isdir(dst):
        shutil.rmtree(dst)
    plain = packed = 0
    for root, _dirs, files in os.walk(src):
        rel = os.path.relpath(root, src)
        out_dir = os.path.join(dst, rel) if rel != "." else dst
        os.makedirs(out_dir, exist_ok=True)
        for name in files:
            path = os.path.join(root, name)
            ext = os.path.splitext(name)[1].lower()
            if ext in GZIP and name not in KEEP_PLAIN:
                with open(path, "rb") as f:
                    raw = f.read()
                if rel == "." and name == "index.html":
                    raw = bundle(src, raw)
                # mtime=0: the same input always gives the same image.
                with open(os.path.join(out_dir, name + ".gz"), "wb") as f:
                    with gzip.GzipFile(filename=name, mode="wb", fileobj=f, compresslevel=9, mtime=0) as z:
                        z.write(raw)
                plain += len(raw)
                packed += os.path.getsize(os.path.join(out_dir, name + ".gz"))
            else:
                shutil.copy2(path, os.path.join(out_dir, name))
    return plain, packed


src = os.path.join(env.subst("$PROJECT_DIR"), "data")  # noqa: F821
if os.path.isdir(src):
    dst = os.path.join(env.subst("$BUILD_DIR"), "data-gz")  # noqa: F821
    before, after = stage(src, dst)
    env.Replace(PROJECT_DATA_DIR=dst)  # noqa: F821
    print(f"gzip_ui: phone UI text files {before // 1024} KB -> {after // 1024} KB gzipped ({dst})")
