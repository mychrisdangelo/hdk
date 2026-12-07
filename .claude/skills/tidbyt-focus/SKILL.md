---
name: tidbyt-focus
description: Set the big word the Tidbyt shows for THIS Claude Code session (e.g. WINDOWS, CLI, TESTS) so you can see from across the room what each session is working on; it replaces the random spinner word. Use when the user asks to set, change or clear the Tidbyt word / focus / label / name for this session.
argument-hint: "[word, or \"clear\"]"
---
# Set this session's word on the Tidbyt

Tidbyt URL from this machine's Claude Code hooks (empty = this session isn't connected to a Tidbyt):
!`grep -ho 'http[^"]*/hooks/decide' "${CLAUDE_PROJECT_DIR}/.claude/settings.local.json" "${CLAUDE_PROJECT_DIR}/.claude/settings.json" ~/.claude/settings.json 2>/dev/null | head -1 | sed 's#/hooks/decide##'; true`

This session: `${CLAUDE_SESSION_ID}`
Requested word: $ARGUMENTS

1. **Pick the word.** Use the requested word. If none was given, suggest one or two short words for what this
   session is working on (from the conversation) and ask which. "clear", "none" or "reset" → empty string
   (the Tidbyt goes back to its spinner words). Keep it short: the device shows at most 16 characters, upper case.
2. **No URL above?** Tell the user this session isn't connected to a Tidbyt (the `tidbyt-connect` skill sets
   that up) and stop.
3. **Send it** with this one Bash call (replace `WORD` only). It reads the Tidbyt URL and token from the same
   hook settings at run time, so the token is never printed or shown:
   ```
   python3 - "WORD" <<'PY'
   import json, os, sys, urllib.request
   files = ["${CLAUDE_PROJECT_DIR}/.claude/settings.local.json", "${CLAUDE_PROJECT_DIR}/.claude/settings.json",
            os.path.expanduser("~/.claude/settings.json")]
   for f in files:
       try: hooks = json.load(open(f)).get("hooks", {})
       except Exception: continue
       for group in hooks.get("PermissionRequest", []):
           for h in group.get("hooks", []):
               import re
               m = re.search(r"(https?://[^' \"]+)/hooks/decide", h.get("url", "") + " " + h.get("command", ""))
               if m:
                   base = m.group(1)
                   t = re.search(r"X-Tidbyt-Token: ([^'\"]+)", h.get("command", ""))
                   tok = (h.get("headers") or {}).get("X-Tidbyt-Token", "") or (t.group(1) if t else "")
                   if tok.startswith("$"): tok = os.environ.get(tok.lstrip("${").rstrip("}"), "")
                   req = urllib.request.Request(base + "/api/v1/focus", method="POST",
                       data=json.dumps({"session_id": "${CLAUDE_SESSION_ID}", "label": sys.argv[1]}).encode(),
                       headers={"Content-Type": "application/json", **({"X-Tidbyt-Token": tok} if tok else {})})
                   try: print(urllib.request.urlopen(req, timeout=5).read().decode())
                   except urllib.error.HTTPError as e: print("HTTP", e.code, e.read().decode()[:200])
                   except OSError as e: print("unreachable:", e)
                   sys.exit()
   print("not connected")
   PY
   ```
4. **Report** in one line: `{"ok":true,"focus":"TESTS"}` → "The Tidbyt now shows TESTS for this session."
   Anything else → say what came back: `unreachable` = the Tidbyt is off or not on this network; `HTTP 401` =
   the token in the hooks is out of date (re-run `tidbyt-connect`); `HTTP 404` = the Tidbyt's firmware predates this feature.
