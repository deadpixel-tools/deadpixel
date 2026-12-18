# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
#
# PlatformIO extra script for the host-side `native` test env only.
# With DP_SANITIZE=1 in the environment (CI sets it), tests are built with
# AddressSanitizer + UndefinedBehaviorSanitizer, so a parser that reads past
# the end of a frame fails the test run instead of passing by luck.
# Off by default: MinGW on Windows doesn't ship the sanitizer runtimes.

import os

Import("env")  # noqa: F821  (provided by PlatformIO)

if os.environ.get("DP_SANITIZE") == "1":
    flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-sanitize-recover=all"]
    env.Append(CCFLAGS=flags, LINKFLAGS=flags)  # noqa: F821
    print("DeadPixel: sanitizers on (ASan + UBSan)")
