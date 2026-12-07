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
3. **Send it** (one Bash call; include the token header only if `$TIDBYT_TOKEN` is set):
   ```
   curl -sS -m 5 -X POST "<URL>/api/v1/focus" -H 'Content-Type: application/json' \
     ${TIDBYT_TOKEN:+-H "X-Tidbyt-Token: $TIDBYT_TOKEN"} \
     -d '{"session_id":"<this session>","label":"<WORD>"}'
   ```
4. **Report** in one line: `{"ok":true,"focus":"TESTS"}` → "The Tidbyt now shows TESTS for this session."
   Anything else (no answer, 401, 404) → say what came back; a 404 means the Tidbyt's firmware is older than
   this feature.
