---
name: tidbyt-connect
description: Opt a Claude Code install (this machine or another on the LAN) into the Tidbyt — discover it, pair on the device screen, install HTTP hooks. Use when asked to connect Claude Code to the Tidbyt, install/remove hooks, or disconnect.
---
# Connect Claude Code to the Tidbyt

The device is self-describing; this skill just follows it. (Phase 2 — check planning.md for status.)

**Connect / disconnect (works today over USB, incl. VPN'd work Macs).** The bridge must be running
(skill `tidbyt-bridge`); the Tidbyt is then `http://127.0.0.1:8064`.
- Status: `python3 tools/tb.py where [--dir PROJECT]` — which settings files are connected.
- Connect: `python3 tools/tb.py connect [--scope local|project|user] [--dir PROJECT]` prints the diff
  only. **Show the user the diff**, then re-run with `--yes`. Scopes: `local` (default) = just this
  project, just you (`.claude/settings.local.json`, git-ignored); `user` = every Claude Code session
  on this Mac (`~/.claude/settings.json`); `project` = shared with the repo (rarely wanted).
- Disconnect: `python3 tools/tb.py disconnect [--scope …] --yes` removes only the Tidbyt hooks
  (identified by their `X-Tidbyt-Host` header); everything else in the file is kept. A `.bak-tidbyt`
  backup is written before every change.
- Running sessions: tell the user to type `/hooks` to reload. New sessions pick it up automatically.
- One-off session without touching settings: `python3 tools/tb.py hooks > /tmp/h.json && claude --settings /tmp/h.json`.

**WiFi / other machines (not yet — Phase 2):**

1. **Discover:** `curl -s --max-time 3 http://claude-tidbyt.local/api/v1/health`. If that fails: `dns-sd -B _claude-tidbyt._tcp` (Ctrl-free: run with `timeout 5`), or `python3 tools/tb.py ip` when USB-connected.
2. **Read the device's instructions:** `curl -s http://<host>/connect.md` and follow them. They are the source of truth if they differ from this file.
3. **Pair:** `curl -s -XPOST http://<host>/api/v1/pair -d '{"hostname":"'$(hostname -s)'"}'` — tell the user to press ✕ on the controller when the Tidbyt shows `PAIR <HOST>?`. The response contains `token`.
4. **Install:** fetch `http://<host>/api/v1/hooks.json`, insert the token header, and **merge** (never overwrite) into `~/.claude/settings.json` (or `.claude/settings.local.json` if the user wants project-only). Show the user the diff before writing.
5. **Verify:** the Tidbyt shows this session's card on the next prompt.

Disconnect: remove only hook entries whose `url` points at the Tidbyt; optionally revoke the machine from the Tidbyt menu.
