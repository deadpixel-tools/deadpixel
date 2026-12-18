# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
#
# PlatformIO extra script (all ESP32 boards): keep the builder's own folder
# names out of the firmware.
#
# Why: the compiler bakes source file paths into the .bin (assert messages,
# __FILE__ in library logging). Built on a PC, those paths start with the
# user's home folder, e.g. C:\Users\<name>\.platformio\..., so a .bin shared
# with a tester or published on the web flasher would carry that name.
# -ffile-prefix-map rewrites the start of every path at compile time:
#   <project folder>      -> .
#   <PlatformIO folder>   -> ~/.platformio   (framework, toolchain, libraries)
#   <home folder>         -> ~               (anything else under it)
# Longest first, so the more specific rule wins. Nothing else changes: the
# code is identical, only the text of the paths is shorter.
#
# Check a build with: strings .pio/build/headless/firmware.bin | grep -i users

import os

Import("env")  # noqa: F821  (provided by PlatformIO)

project = env.subst("$PROJECT_DIR")  # noqa: F821
core = env.subst("$PROJECT_CORE_DIR")  # noqa: F821  (~/.platformio unless moved)
home = os.path.expanduser("~")

maps = []
for path, alias in ((project, "."), (core, "~/.platformio"), (home, "~")):
    if not path:
        continue
    for variant in {path, os.path.realpath(path), path.replace("\\", "/")}:
        maps.append((variant, alias))
maps.sort(key=lambda m: len(m[0]), reverse=True)

flags = [f"-ffile-prefix-map={p}={a}" for p, a in maps]
env.Append(CCFLAGS=flags, ASFLAGS=flags)  # noqa: F821
