---
name: tidbyt-repoint
description: Update the Tidbyt's address in every Claude Code connection on this Mac (hooks + MCP server) — when the Tidbyt got a new IP, moved networks, or hooks/MCP can't reach it but the device is on. Use when asked to update/fix/change the Tidbyt address or IP, or "the Tidbyt stopped showing my sessions".
---
# Point Claude Code at the Tidbyt's current address

Standalone: `repoint.py` (next to this file) needs only python3 — this folder can be copied to
`~/.claude/skills/` on any Mac. It never prints the token.

1. Dry run (shows every file and the old → new address):
   `python3 "${CLAUDE_SKILL_DIR:-.claude/skills/tidbyt-repoint}/repoint.py"`
   - Default target is `http://claude-tidbyt.local`: the name follows the Tidbyt when its IP changes (lookups are
     instant since firmware 2026-12-06), so prefer it.
   - Name not found (network blocks mDNS, e.g. some work WiFi)? Ask the user for the IP on the Tidbyt
     (PS → NETWORK) and add `--to <ip>`.
   - It checks the Tidbyt answers there and accepts this Mac's token before changing anything.
2. **Show the user the list**, then re-run with `--yes` (a `.bak-tidbyt` copy is kept of each file).
3. Tell the user: type `/hooks` in running sessions; restart them (or `/mcp` → reconnect) for the MCP server.

Errors: "doesn't accept this Mac's token" → it's a different or re-flashed Tidbyt: use `tidbyt-connect`.
"Nothing to change" with no connections → use `tidbyt-connect`. USB bridge entries (127.0.0.1:8064) are left alone.
