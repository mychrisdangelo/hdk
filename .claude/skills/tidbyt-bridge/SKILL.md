---
name: tidbyt-bridge
description: Run the USB tether bridge so Claude Code on this Mac (and, opt-in, other LAN machines) reaches the USB-connected Tidbyt at http://127.0.0.1:8064 — no device WiFi needed (works on VPN'd work laptops). Use when asked to start/stop/check the bridge, use the Tidbyt over USB, or when hooks can't reach the device.
---
# USB tether bridge

`tools/bridge.py` serves the device's HTTP API on `127.0.0.1:8064` and carries each request over the USB
serial cable (protocol: `src/core/tether.h`). It owns the serial port while it runs.

**Dev/debug tool only.** The product is the Tidbyt on the network (WiFi); never install or leave the bridge running
on the user's Mac (no launchd, no detached processes). Run it as a background task of the current session.

**Start** (background task of this session):
`python3 tools/tb.py bridge` → prints `bridge ready http://127.0.0.1:8064`.
Options: `--port /dev/cu.usbserial-…` · `--http-port N` · `--relay` (listen on the LAN so other machines can
use the Tidbyt — tell the user this exposes it on the network) · `--max-field N` (hook string trimming).

**Check:** `curl -s http://127.0.0.1:8064/bridge/health | python3 -m json.tool` — `device:true` means the
Tidbyt answered HELLO; `link.bad` counts garbled frames (should stay 0). Device health:
`python3 tools/tb.py health` (auto-uses the bridge).

**While it runs:**
- device logs → `logs/device.log` (`tb.py monitor` can't open the port); bridge log → `logs/bridge.log`
- screen: `python3 tools/tb.py screen` (auto-uses the bridge)
- flash / monitor / backup / restore / ip **stop the bridge automatically** to free the port (they don't
  restart it — start it again yourself if needed). It auto-reconnects if the cable is replugged.

**Point Claude Code at it:** `python3 tools/tb.py hooks --url http://127.0.0.1:8064 --host $(hostname -s)`
prints the hooks block (see tidbyt-connect for installing it).

**Guarantees:** if the Tidbyt is unplugged/rebooting, hooks get `{}` instantly (Claude Code falls back to
its own prompt); if Claude Code gives up on a prompt, the bridge cancels it on the device.

**Stop:** `pkill -f tools/bridge.py`.
