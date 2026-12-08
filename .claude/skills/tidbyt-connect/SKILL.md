---
name: tidbyt-connect
description: Opt a Claude Code install (this machine or another on the LAN) into the Tidbyt — discover it, pair on the device screen, install HTTP hooks. Use when asked to connect Claude Code to the Tidbyt, install/remove hooks, or disconnect.
---
# Connect Claude Code to the Tidbyt

Nothing is installed on the Mac: connecting = HTTP hooks in a Claude Code settings file. That's all.

**Over WiFi (the product path; USB only for power).** The Tidbyt is `http://claude-tidbyt.local`.
1. Discover: `curl -s --max-time 3 http://claude-tidbyt.local/api/v1/health` (use curl/Bash — WebFetch refuses
   `.local`). No answer → `timeout 5 dns-sd -B _claude-tidbyt._tcp`, or read the IP on the Tidbyt (idle screen,
   or PS → Home → the green network row), or `python3 tools/tb.py ip` when it's on USB.
2. Connect (dry run, shows the diff with the token redacted):
   `python3 tools/tb.py connect --url http://claude-tidbyt.local [--scope local|project|user] [--dir PROJECT]`
   It resolves the name, checks `/api/v1/health`, checks the device accepts our token, then prints the diff.
   **Show the user the diff**, then re-run with `--yes`.
   - The hooks carry `X-Tidbyt-Token` (the token `tb.py flash` baked into the firmware: `$TIDBYT_TOKEN` or
     `.device-token`, gitignored). Never print the token. Until on-screen pairing lands (planning §4b), every
     machine uses this one shared token.
   - `--pin-ip` writes the current IP instead of `.local` (only with a DHCP reservation; for networks that block mDNS).
   - "does not accept our token" → the device was flashed from another checkout: re-flash with `tb.py flash`.
   - **Pairing (no token on this Mac, or `--pair`):** `tb.py connect --url … --yes` asks the Tidbyt; it shows
     CONNECT <THIS MAC>? CODE 1234. Over HTTPS (current firmware) tb.py does **not** print the code: it prints
     `ENTER CODE <path>`. Ask the user *"What 4-digit code does the Tidbyt show?"* and write just their answer to
     that file (`printf 1234 > <path>`), or pass `--code-file PATH` up front. **Never guess or derive the code**
     (not from logs, the sim, the network): the person reading the Tidbyt's screen is the man-in-the-middle check.
     Wrong code → tb.py says STOP (someone may be impersonating the Tidbyt), writes nothing and sends no token:
     relay that, don't retry on your own. The user also presses ✕ on the controller (○ refuses). The computer
     gets its own token, written straight into the hooks (never printed). Old firmware (plain HTTP) still prints
     the code on both sides: tell the user to compare it.
     If this Mac already has the Tidbyt's key pinned and the Tidbyt answers without HTTPS, tb.py waits ~30 s and
     stops: it never falls back to plain HTTP, and on plain HTTP it only ever tries tokens that already go there
     in cleartext.
     Remove a computer: Admin page → Remove, or PS → COMPUTERS, △ △. (There is no MCP server any more; connect
     removes a leftover `tidbyt` MCP entry.)
   - **Other computers, no repo:** the Tidbyt's Admin page gives a one-line Terminal command
     (`curl -s http://claude-tidbyt.local/connect.py | python3 - --url http://claude-tidbyt.local --yes`; `--remove --yes` to undo).
3. Running sessions: tell the user to type `/hooks` to reload. New sessions pick it up automatically.
4. Verify: the Tidbyt shows this session on the next prompt.

**Over USB (dev/debug, VPN'd work Macs).** Start the bridge (skill `tidbyt-bridge`), then
`python3 tools/tb.py connect` (default URL `http://127.0.0.1:8064`; the cable is trusted, no token).

**Status / disconnect**
- `python3 tools/tb.py where [--dir PROJECT]` — which settings files are connected.
- `python3 tools/tb.py disconnect [--scope …] --yes` removes only the Tidbyt hooks (identified by their
  `X-Tidbyt-Host` header); everything else is kept. A `.bak-tidbyt` backup is written before every change.
- One-off session without touching settings: `python3 tools/tb.py hooks --url … > /tmp/h.json && claude --settings /tmp/h.json`.

Scopes: `local` (default) = just this project, just you (`.claude/settings.local.json`, git-ignored — the right
place for a token); `user` = every Claude Code session on this Mac (`~/.claude/settings.json`); `project` = shared
with the repo (don't, with a token in it).

**Other machines** (no repo): planned — the device will serve `/connect.md` and pair by an on-screen code.
