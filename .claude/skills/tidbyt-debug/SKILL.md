---
name: tidbyt-debug
description: Capture and analyse the Tidbyt serial log (boot, crashes, Guru Meditation, heap, WiFi/BT issues). Use when asked to monitor, see logs, debug, or diagnose the device.
---
# Debug via serial

`pio device monitor` is interactive and unusable from Claude Code; use the non-interactive capture instead:

- Fresh boot log: `python3 tools/tb.py monitor --seconds 20`
- Attach without reboot: `python3 tools/tb.py monitor --no-reset --seconds 30`
- Filter: `--grep 'wifi|bt|http|heap'`

- Live state without rebooting: `python3 tools/tb.py health --serial`; see the screen: `python3 tools/tb.py screen` (tidbyt-screen skill).

Every capture is saved to `logs/serial-*.log` — read the file for full context.

Triage checklist:
1. `Guru Meditation` / `Backtrace:` → decode addresses: `~/.platformio/packages/toolchain-xtensa-esp32/bin/xtensa-esp32-elf-addr2line -pfiaC -e .pio/build/tidbyt/firmware.elf <addrs>`
2. Boot loop (`rst:0xc`, repeated banner) → look at the last log line before reset.
3. Heap: our firmware logs `heap internal=… psram=…` periodically; falling internal heap = leak.
4. Each module logs with its own tag (`main`, `wifi`, `http`, `bt`, `ui`, `hooks`) — grep by tag.

Report findings with the exact log lines, the suspected cause, and the next step.

**If the USB bridge is running** it owns the serial port: read `logs/device.log` (device logs, timestamped) and `logs/bridge.log` instead of `tb.py monitor`.
