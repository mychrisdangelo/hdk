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
  HOOK_STOP_FAILURE,       // the turn ended on an API error (rate limit, billing, overload…) instead of Stop
  HOOK_PERMISSION_DENIED,  // auto mode's classifier refused a tool call
} hook_kind_t;

#define HOOK_MAX_QUESTIONS 4
#define HOOK_MAX_OPTIONS 4
#define HOOK_MAX_BG 4  // background_tasks entries kept by name (the count covers them all)
#define HOOK_SAY_MAX 320  // what Claude said / you typed, as received (the session keeps APP_SAID_MAX of it, cleaned)

// Tools whose allow must echo the tool input as updatedInput, or Claude Code ignores the allow and asks in the
// terminal anyway (hooks docs, "Tools that require user interaction"). ExitPlanMode is the one that reaches
// PermissionRequest; AskUserQuestion is answered on PreToolUse with its own updatedInput (hook_reply_question).
bool hook_tool_needs_input_echo(const char* tool_name);

typedef struct {
  char type[12];   // "shell" "subagent" "monitor" "workflow" "teammate"… (Claude Code's own label)
  char label[32];  // what it is: description, else command / agent type / workflow name
} hook_bg_task_t;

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
  char cwd[256];              // cwd as sent (the web page shows the session's own, shorter copy); long enough to
  bool cwd_trimmed;           // check a tool's path is inside it (MODE's forced ask). trimmed → never "inside"
  // Added by our own hook command (tools/tb.py hooks_config), not by Claude Code: the git branch of the project
  // and Claude Code's own AI title for the session (its transcript's latest "ai-title"). Empty = not sent.
  char branch[32];
  char title[64];
  // What was said, longer than detail (the READ view): UserPromptSubmit "prompt" (you), Stop "last_assistant_message"
  // (Claude's final message), or PreToolUse "tidbyt_say" — Claude's latest text from its transcript (the "⏺ …"
  // narration between tool calls; Claude Code doesn't put it in any hook), added by our hook command. "" = none.
  char say[HOOK_SAY_MAX];
  char tool_name[32];
  char detail[160];           // human summary: command / file / prompt / message
  char summary[96];           // Claude's own short description of the tool call (Bash "description"), or ""
  char notification_type[24];
  char permission_mode[20];   // "default" "auto" "acceptEdits" "plan" "bypassPermissions"…; "" if absent
  int background_tasks;       // Stop: length of background_tasks[]; -1 when the event doesn't say
  int bg_agents;              // …of which subagents / teammates
  int n_bg;                   // entries kept in bg[] (≤ HOOK_MAX_BG)
  hook_bg_task_t bg[HOOK_MAX_BG];
  char error[48];             // StopFailure: error type ("rate_limit"); PostToolUseFailure: first line ("Exit code 1")
  bool is_interrupt;          // PostToolUseFailure: the tool was aborted, not failed
  char reason[24];            // SessionEnd: "clear" "resume" "logout" "prompt_input_exit" "other"
  char source[12];            // SessionStart: "startup" "resume" "clear" "compact" "fork"
  char agent_id[48];          // SubagentStart/Stop (and any hook fired inside a subagent); "" if absent
  char agent_type[32];        // "Explore", "general-purpose"…; "" for Claude Code's internal agents
  bool has_agent_type;        // the field was present (even if empty)
  bool input_trimmed;         // tool_input lost text to the transports' trimming (jsontrim marker inside)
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
// The general allow: + updatedInput (the tool's input, echoed whole) when updated_input_json is non-NULL. Required
// for ExitPlanMode (hook_tool_needs_input_echo). updatedInput REPLACES the input, so only ever pass an untrimmed one.
char* hook_reply_permission_allow_ex(const char* suggestions_json_or_null, const char* mode, const char* updated_input_json);
char* hook_reply_permission_deny(const char* message, bool interrupt);  // interrupt → Claude stops (like Esc)
// PreToolUse: make Claude Code ask for this tool ({permissionDecision:"ask"}): a PermissionRequest follows, the only
// place a hook can switch the permission mode (setMode). Used for a MODE picked on the Tidbyt (sessions.c).
char* hook_reply_pre_tool_ask(const char* reason);
// A note for Claude, mid-turn: {hookSpecificOutput:{hookEventName, additionalContext}}. Claude Code shows it to
// Claude as a system reminder next to the tool result (Pre/PostToolUse, PostToolUseFailure) or the prompt
// (UserPromptSubmit). Other kinds → "{}".
char* hook_reply_context(hook_kind_t kind, const char* text);
// "Stop now" for a status hook (○ while Claude works): {continue:false, stopReason}; for PreToolUse the
// tool call is also denied (continue:false alone doesn't block it).
char* hook_reply_stop(hook_kind_t kind, const char* reason);
// Stop hook: "don't finish yet — do this" ({decision:block, reason}); Claude continues with reason as its instruction.
char* hook_reply_continue(const char* instruction);
// answers[i] = comma-joined labels for question i (same order as questions in tool_input).
char* hook_reply_question(const char* tool_input_json, const char* const* answers, int n_answers);
