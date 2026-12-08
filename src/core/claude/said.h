// The latest exchange in a session, for the READ view: your prompt (UserPromptSubmit → session.you) and Claude's
// latest words (session.said): its narration between tool calls ("⏺ Merging the branch…", from our PreToolUse hook
// command) or its final message (Stop). A new prompt leaves Claude's last words alone until Claude says more.
// Text is cleaned for the panel's ASCII font: typographic UTF-8 → ASCII (’ → ', — → -, … → ...), markdown marks
// and symbols the font can't draw dropped, whitespace collapsed, bounded without ever splitting a character.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "core/app.h"
#include "core/hooks.h"

// Clean `in` (UTF-8, may be truncated mid-character) into `out` (n bytes, always terminated, ASCII only).
// Returns the length written.
size_t said_clean(char* out, size_t n, const char* in);
// Fingerprint of Claude's text, the same whichever way it reached us (the hook command turns " into ' and \n into a
// space; Stop's last_assistant_message arrives raw): the first 96 cleaned characters, " folded into '.
uint32_t said_key(const char* clean);
// Apply a parsed hook to the session's `you` / `said` (no-op for events that say nothing). Logs what changed.
void said_on_hook(session_t* s, const hook_t* h, uint32_t now);
