// Shrinks hook bodies before parsing: Claude Code sends whole file contents, diffs and tool output in its hooks
// (hundreds of KB). The device only shows short summaries, so long JSON string values are cut in place,
// exactly like tools/bridge.py's compact() does before the USB wire:   "xxxx…[+N]"
//
// AskUserQuestion bodies are never touched: their tool_input is echoed back verbatim in the answer.
// ExitPlanMode bodies are kept whole too, up to JSONTRIM_VERBATIM_MAX: approving a plan must echo the plan as
// updatedInput (which replaces the input), so a trimmed plan can't be approved from the Tidbyt. A bigger one is
// trimmed like any other body; the core then sees the marker (hook_t.input_trimmed) and lets the terminal ask.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define JSONTRIM_DEFAULT_MAX_FIELD 1024
#define JSONTRIM_VERBATIM_MAX (32 * 1024)  // ExitPlanMode bodies up to this stay whole (tools/bridge.py: same)

typedef struct {
  size_t strings_trimmed;  // how many string values were cut
  size_t bytes_saved;      // input length - output length
} jsontrim_stats_t;

// Truncates every JSON string literal (values and keys) whose raw (escaped) length is greater than
// max_field + 16 to about max_field bytes plus a "…[+N]" marker (N = raw bytes removed). Never splits an
// escape sequence or a UTF-8 character. Works in place; returns the new length (<= len) and writes a NUL
// at buf[new_len] if new_len < len. Malformed input (e.g. an unterminated string) is copied through as is.
size_t json_trim_long_strings(char* buf, size_t len, size_t max_field, jsontrim_stats_t* stats);

// True if the body must stay byte-for-byte: an AskUserQuestion tool call (any size), or an ExitPlanMode one of
// at most JSONTRIM_VERBATIM_MAX bytes.
bool hook_body_is_verbatim(const char* buf, size_t len);

// The transports' entry point: trims unless hook_body_is_verbatim(). Returns the new length.
size_t hook_body_compact(char* buf, size_t len, size_t max_field, jsontrim_stats_t* stats);
