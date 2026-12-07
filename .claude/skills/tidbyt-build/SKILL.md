---
name: tidbyt-build
description: Build the Claude Tidbyt firmware (ESP-IDF via PlatformIO) without flashing. Use when asked to build, compile, or check that firmware compiles.
---
# Build firmware

1. Run `python3 tools/tb.py build` (default env `tidbyt` = Gen1, our device). Use `--env tidbyt-gen2` only if the user says so.
2. Report: pass/fail, firmware size (KiB) from the log, and the first compiler error verbatim if it failed (`grep -n "error:"` the output).
3. If it fails on missing submodules, run `python3 tools/tb.py doctor` and follow its advice.

First build downloads the toolchain and can take several minutes — run it with a long timeout or in the background.
