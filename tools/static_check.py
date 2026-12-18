#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
"""Static analysis: cppcheck reads src/ looking for bugs, without running it.

    pip install cppcheck==1.5.3      # cppcheck 2.22 (once; works on Windows too)
    python tools/static_check.py     # from the repo root; exit code 0 = PASS

Checks our own code once per board (BOARD_HEADLESS, BOARD_CYD28,
BOARD_DEVKIT_OLED), so board-only files are covered. Fails only on
cppcheck "error" findings (leaks, out-of-bounds, use after scope); warnings
and style findings are printed as advice.

Library headers (ArduinoJson, the Arduino core) are deliberately NOT on the
include path: cppcheck can't expand ArduinoJson's macros and then silently
skips the whole file. That's also why `pio check` isn't used.

Suppressed everywhere (reasons):
  badBitmaskCheck, clarifyCondition  ArduinoJson's `params["x"] | default`
                                     looks like a bitwise OR to cppcheck
  useStlAlgorithm                    desktop-style advice; plain loops over
                                     fixed arrays are clearer, no allocation
  unusedFunction                     handlers are registered by pointer
  missingInclude(System)             library headers are left out on purpose
Silence one intended line with `// cppcheck-suppress <id>` above it, plus why.
"""

from __future__ import annotations

import shutil
import subprocess
import sys

BOARDS = {
    # Same files each build leaves out (build_src_filter in platformio.ini).
    "headless": ["-DBOARD_HEADLESS=1", "-isrc/frontend/screen", "-isrc/frontend/oled"],
    "cyd28": ["-DBOARD_CYD28=1", "-isrc/frontend/oled", "-isrc/frontend/screen_none.cpp"],
    "devkit-oled": ["-DBOARD_DEVKIT_OLED=1", "-isrc/frontend/screen",
                    "-isrc/frontend/screen_none.cpp"],
}

SUPPRESS = [
    "missingInclude", "missingIncludeSystem", "unusedFunction",
    "badBitmaskCheck", "clarifyCondition", "useStlAlgorithm",
    "checkersReport", "unmatchedSuppression",
]

COMMON = [
    "--enable=warning,style,performance,portability",
    "--inline-suppr", "--std=c++17", "--language=c++", "--quiet",
    "-DARDUINO=10812", "-DESP32=1", "-DPROGMEM=", "-Isrc",
    "--template={severity}|{id}|{file}:{line}|{message}",
] + [f"--suppress={s}" for s in SUPPRESS]


def main() -> int:
    exe = shutil.which("cppcheck")
    if not exe:
        print("cppcheck not found: pip install cppcheck==1.5.3")
        return 2
    errors = 0
    seen: set[str] = set()
    for board, flags in BOARDS.items():
        res = subprocess.run([exe, *COMMON, *flags, "src"],
                             capture_output=True, text=True)
        lines = [l for l in (res.stdout + res.stderr).splitlines() if l.count("|") >= 3]
        board_errors = 0
        for line in lines:
            sev, cid, where, msg = line.split("|", 3)
            if line in seen:
                continue
            seen.add(line)
            print(f"[{board}] {sev.upper():11} {where}  {msg}  [{cid}]")
            if sev == "error":
                board_errors += 1
        errors += board_errors
        print(f"{'FAIL' if board_errors else 'PASS'}  {board}: {board_errors} error(s)")
    print(f"\n{'FAIL' if errors else 'PASS'}: {errors} error(s) in total")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
