---
name: tidbyt-ip
description: Find the Tidbyt's IP address / URL on the LAN (mDNS claude-tidbyt.local, falling back to the serial boot log). Use when asked for the device IP, address, or how to reach it.
---
# Find the device

1. `python3 tools/tb.py ip` — resolves `claude-tidbyt.local` via mDNS; if that fails and the device is on USB,
   reboots it and parses `got ip: …` from the boot log. Prints the IP on stdout.
2. Confirm it's alive: `curl -s --max-time 3 http://claude-tidbyt.local/api/v1/health` (curl, not WebFetch —
   WebFetch refuses `.local`). Without a token you get only `{ok,name,api,version}`; `python3 tools/tb.py health
   --host claude-tidbyt.local` sends the token and shows wifi state, IP, RSSI, heap.
3. List devices: `timeout 5 dns-sd -B _claude-tidbyt._tcp`.
4. On the Tidbyt itself: the idle screen shows the IP and name; PS → Home → the green network row shows the IP.

No IP at all → WiFi isn't configured in the firmware: the user must create `.env` (`cp .env.example .env`, fill
`TIDBYT_WIFI_SSID` + `TIDBYT_WIFI_PASSWORD`) and re-flash (`tb.py flash`). Never ask for or handle the password.
