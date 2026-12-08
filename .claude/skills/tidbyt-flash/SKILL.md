---
name: tidbyt-flash
description: Build and flash firmware to the USB-connected Tidbyt, then verify it boots. Use when asked to flash, upload, deploy, or run on the device.
---
# Flash the device

Flashing overwrites the device firmware. The stock image is backed up in `backups/` (see tidbyt-restore).

1. `python3 tools/tb.py doctor` — must report a port and at least one backup. If no backup, run `python3 tools/tb.py backup` first.
2. `python3 tools/tb.py flash` — bakes in WiFi creds from `.env` and the API token (`$TIDBYT_TOKEN` or `.device-token`, generated once, gitignored). If `.env` is missing or the SSID is empty the device runs USB-only: tell the user to `cp .env.example .env` and fill both WiFi keys themselves (never ask for or handle the password, never print `.env`).
3. Verify: `python3 tools/tb.py monitor --seconds 20` — boot banner `claude-tidbyt boot`, `wifi: got ip: …`, `wifi: mDNS: claude-tidbyt.local`, `http: HTTP API on :80`, `heap @after-http` (internal heap), and no `E (` / `Guru Meditation` lines. Then `curl -s http://claude-tidbyt.local/api/v1/health`.
   - `tcsetattr: Invalid argument` / `termios.error 22` when opening the port = the Mac's USB-serial link is wedged: ask the user to unplug and replug the USB cable.
4. Report pass/fail with the relevant log lines. If it crash-loops, switch to the tidbyt-debug skill.
