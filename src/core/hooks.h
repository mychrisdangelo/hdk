// Claude Code hook JSON (http hooks) → typed struct, and decision replies → JSON.
// Contract source: Claude Code hooks docs, checked 2026-12-06 (see planning.md §2).
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum {
  HOOK_UNKNOWN = 0,
  HOOK_SESSION_START,
  HOOK_USER_PROMPT_SUBMIT,
  HOOK_PRE_TOOL_USE,
  HOOK_POST_TOOL_USE,
  HOOK_POST_TOOL_USE_FAILURE,
  HOOK_PERMISSION_REQUEST,
  HOOK_NOTIFICATION,
  HOOK_STOP,
  HOOK_SESSION_END,
  HOOK_SUBAGENT_START,
  HOOK_SUBAGENT_STOP,
} hook_kind_t;

#define HOOK_MAX_QUESTIONS 4
#define HOOK_MAX_OPTIONS 4

typedef struct {
  char header[24];
  char text[128];
  bool multi;
  int n_options;
  char options[HOOK_MAX_OPTIONS][48];
} hook_question_t;

typedef struct {
  hook_kind_t kind;
  char event_name[32];
  char session_id[48];
  char cwd_base[32];          // basename(cwd) → project name
  char tool_name[32];
  char detail[160];           // human summary: command / file / prompt / message
  char summary[96];           // Claude's own short description of the tool call (Bash "description"), or ""
  char notification_type[24];
  char permission_mode[20];   // "default" "auto" "acceptEdits" "plan" "bypassPermissions"…; "" if absent
  int background_tasks;       // Stop: length of background_tasks[]; -1 when the event doesn't say
  // AskUserQuestion
  int n_questions;
  hook_question_t questions[HOOK_MAX_QUESTIONS];
  // heap copies (caller frees with hook_free): needed to build replies later
  char* tool_input_json;      // tool_input, unformatted
  char* suggestions_json;     // permission_suggestions array (PermissionRequest), or NULL
} hook_t;

// Returns 0 on success. On error, *err points to a static message.
int hook_parse(const char* body, size_t len, hook_t* out, const char** err);
void hook_free(hook_t* h);
const char* hook_kind_name(hook_kind_t k);

// Replies (malloc'd, caller frees). NULL on OOM.
char* hook_reply_empty(void);
char* hook_reply_permission_allow(const char* suggestions_json_or_null);  // non-NULL → "always allow"
// Allow, and switch the session's permission mode ("default" "acceptEdits" "plan"...) with a setMode
// PermissionUpdate (destination "session"), after any suggestions. The only way a hook can change the mode:
// it rides on a permission answer. mode NULL/"" = hook_reply_permission_allow.
char* hook_reply_permission_allow_mode(const char* suggestions_json_or_null, const char* mode);
char* hook_reply_permission_deny(const char* message, bool interrupt);  // interrupt → Claude stops (like Esc)
// "Stop now" for a status hook (○ while Claude works): {continue:false, stopReason}; for PreToolUse the
// tool call is also denied (continue:false alone doesn't block it).
char* hook_reply_stop(hook_kind_t kind, const char* reason);
// Stop hook: "don't finish yet — do this" ({decision:block, reason}); Claude continues with reason as its instruction.
char* hook_reply_continue(const char* instruction);
// answers[i] = comma-joined labels for question i (same order as questions in tool_input).
char* hook_reply_question(const char* tool_input_json, const char* const* answers, int n_answers);
