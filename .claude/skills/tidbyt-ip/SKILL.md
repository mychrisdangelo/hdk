---
name: tidbyt-ip
description: Find the Tidbyt's IP address / URL on the LAN (mDNS claude-tidbyt.local, falling back to the serial boot log). Use when asked for the device IP, address, or how to reach it.
---
# Find the device

1. `python3 tools/tb.py ip` — tries `claude-tidbyt.local` via mDNS, else reboots the device over USB and parses the IP from the boot log. Prints the IP on stdout.
2. Confirm it's alive: `curl -s --max-time 3 http://<ip>/api/v1/health` (available from Phase 2).
3. Tell the user the base URL `http://<ip>` and that the screen's Network view shows the same IP and a QR code.
