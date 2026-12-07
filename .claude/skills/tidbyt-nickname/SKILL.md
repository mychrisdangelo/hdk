---
name: tidbyt-nickname
description: Set the NAME of THIS Claude Code session on the Tidbyt, what you want to see it as from across the room (e.g. WINDOWS, CLI, TESTS). It's the big word on the session's Tidbyt screen, in place of the random spinner word. Use when the user asks to set, change or clear this session's Tidbyt name / nickname / word / focus / label / tag.
argument-hint: "[name, or \"clear\"]"
---
# Set this session's name on the Tidbyt

Tidbyt URL from this machine's Claude Code hooks (empty = this session isn't connected to a Tidbyt):
!`grep -ho 'http[^"]*/hooks/decide' "${CLAUDE_PROJECT_DIR}/.claude/settings.local.json" "${CLAUDE_PROJECT_DIR}/.claude/settings.json" ~/.claude/settings.json 2>/dev/null | head -1 | sed 's#/hooks/decide##'; true`

This session: `${CLAUDE_SESSION_ID}`
Requested name: $ARGUMENTS

Without a name the Tidbyt already shows the session by itself: the spinner word, and under it REPO:BRANCH @ MACHINE
and Claude Code's own title for the session (the hooks send those; no model call). A name only replaces the
big word. The user can also name sessions on the Tidbyt's web page (Sessions: type, or Suggest) or on the device
(PS → session → NAME: PICK A NAME from ~300 ideas, or TYPE A NAME letter by letter).

1. **Pick the name.** Use the requested one. If none was given, suggest one or two short words for what this
   session is working on (from the conversation) and ask which. "clear", "none" or "reset" → empty string
   (back to the automatic look). Keep it short: the device shows at most 16 characters, upper case.
2. **No URL above?** Tell the user this session isn't connected to a Tidbyt (the `tidbyt-connect` skill sets
   that up) and stop.
3. **Send it** with this one Bash call (replace `NAME` only). It reads the Tidbyt URL and token from the same
   hook settings at run time, so the token is never printed or shown:
   ```
   python3 - "NAME" <<'PY'
   import json, os, re, sys, urllib.error, urllib.request
   files = ["${CLAUDE_PROJECT_DIR}/.claude/settings.local.json", "${CLAUDE_PROJECT_DIR}/.claude/settings.json",
            os.path.expanduser("~/.claude/settings.json")]
   def post(base, path, body, tok):
       req = urllib.request.Request(base + path, method="POST", data=json.dumps(body).encode(),
           headers={"Content-Type": "application/json", **({"X-Tidbyt-Token": tok} if tok else {})})
       return urllib.request.urlopen(req, timeout=5).read().decode()
   for f in files:
       try: hooks = json.load(open(f)).get("hooks", {})
       except Exception: continue
       for group in hooks.get("PermissionRequest", []):
           for h in group.get("hooks", []):
               m = re.search(r"(https?://[^' \"]+)/hooks/decide", h.get("url", "") + " " + h.get("command", ""))
               if not m: continue
               base = m.group(1)
               t = re.search(r"X-Tidbyt-Token: ([^'\"]+)", h.get("command", ""))
               tok = (h.get("headers") or {}).get("X-Tidbyt-Token", "") or (t.group(1) if t else "")
               if tok.startswith("$"): tok = os.environ.get(tok.lstrip("${").rstrip("}"), "")
               sid = "${CLAUDE_SESSION_ID}"
               try: print(post(base, "/api/v1/nickname", {"session_id": sid, "nickname": sys.argv[1]}, tok))
               except urllib.error.HTTPError as e:
                   if e.code != 404: print("HTTP", e.code, e.read().decode()[:200]); sys.exit()
                   try: print(post(base, "/api/v1/focus", {"session_id": sid, "label": sys.argv[1]}, tok))  # older firmware
                   except urllib.error.HTTPError as e2: print("HTTP", e2.code, e2.read().decode()[:200])
                   except OSError as e2: print("unreachable:", e2)
               except OSError as e: print("unreachable:", e)
               sys.exit()
   print("not connected")
   PY
   ```
4. **Report** in one line: `{"ok":true,"name":"TESTS",…}` (older firmware: `"nickname"` / `"focus"`) → "The Tidbyt
   now shows this session as TESTS." Anything else → say what came back: `unreachable` = the Tidbyt is off or not
   on this network; `HTTP 401` = the token in the hooks is out of date (re-run `tidbyt-connect`).
