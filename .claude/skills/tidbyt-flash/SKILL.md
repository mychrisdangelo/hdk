---
name: tidbyt-flash
description: Build and flash firmware to the USB-connected Tidbyt, then verify it boots. Use when asked to flash, upload, deploy, or run on the device.
---
# Flash the device

Flashing overwrites the device firmware. The stock image is backed up in `backups/` (see tidbyt-restore).

1. `python3 tools/tb.py doctor` — must report a port and at least one backup. If no backup, run `python3 tools/tb.py backup` first.
2. `python3 tools/tb.py flash` (reads WiFi creds from `.env`; warn the user if `.env` is missing — device will have no WiFi).
3. Verify: `python3 tools/tb.py monitor --seconds 15` and check for our boot banner `claude-tidbyt boot` and no `E (` / `Guru Meditation` lines.
4. Report pass/fail with the relevant log lines. If it crash-loops, switch to the tidbyt-debug skill.
