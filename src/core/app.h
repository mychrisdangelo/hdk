// App state + reducer. One owner (the app task / sim loop) calls app_* functions;
// they never block and report side effects through fx_list_t for the shell to execute.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/hooks.h"
#include "core/input.h"
#include "core/ui/fb.h"

#define APP_MAX_SESSIONS 12
#define APP_MAX_PENDING 8
#define APP_VERSION "0.4.0-wifi"
#define APP_DEFAULT_DECIDE_TIMEOUT_MS 240000u  // < hook timeout (300s) so we always answer first
// A working session with no hook for this long may be gone (bridge stopped, WiFi dropped, laptop asleep) or
// just busy in one long step: the screen says "NO NEWS" instead of pretending it's still spinning.
#define APP_QUIET_MS 180000u

enum { STOP_NONE, STOP_DONE, STOP_TOO_LATE };
#define APP_FOCUS_MAX 16
typedef enum { SESS_IDLE, SESS_THINKING, SESS_TOOL, SESS_NEEDS_YOU, SESS_DONE } sess_status_t;

typedef struct {
  bool used;
  char host[20];        // machine label (X-Tidbyt-Host header), "local" if absent
  char id[48];          // Claude Code session_id
  char project[24];     // basename(cwd)
  sess_status_t status;
  char tool[24];
  char detail[160];     // what it's doing / last message
  uint16_t subagents;
  char mode[20];        // Claude Code permission mode (last seen)
  int16_t bg_tasks;     // background tasks at last Stop; -1 unknown
  uint32_t turn_ms;     // when the current turn started (UserPromptSubmit), for the elapsed timer
  bool stop_requested;  // ○ pressed while working: the session's next hook answers "stop"
  uint8_t stop_outcome; // what happened to the last ○: STOP_NONE / STOP_DONE (Claude stopped) / STOP_TOO_LATE
  bool wait_for_me;     // □ on the session screen: when Claude finishes, hold the turn for a quick reply
  char focus[APP_FOCUS_MAX + 1];  // the word you chose for this session ("TESTS"); replaces the spinner word
  uint32_t created_ms, updated_ms;
} session_t;

// PEND_STOP: Claude finished a turn in a session with "wait for me" on; held until you pick a quick reply.
typedef enum { PEND_PERMISSION, PEND_QUESTION, PEND_STOP } pend_kind_t;

// Quick replies offered when Claude finishes (PEND_STOP). instruction NULL = let Claude finish.
typedef struct {
  const char* label;        // on screen (upper case, short)
  const char* instruction;  // sent to Claude as the Stop hook's reason
} quick_reply_t;
int app_quick_replies(const quick_reply_t** out);

typedef struct {
  bool used;
  uint32_t req_id;      // HTTP request parked by the shell
  int session;          // index into sessions
  pend_kind_t kind;
  char tool[24];
  char detail[160];
  char* tool_input_json;   // owned
  char* suggestions_json;  // owned, may be NULL
  int n_questions;
  hook_question_t questions[HOOK_MAX_QUESTIONS];
  uint8_t chosen[HOOK_MAX_QUESTIONS];  // bitmask of options per question
  uint8_t q_index, cursor;             // UI progress through questions
  uint32_t created_ms, deadline_ms;
  uint32_t seq;                         // arrival order
} pending_t;

// VIEW_HOME = the focused session (terminal-style). VIEW_MENU = PS button: sessions + apps list.
typedef enum { VIEW_HOME, VIEW_PROMPT, VIEW_MENU, VIEW_DIAG } view_t;

// One row of the PS menu.
typedef enum { MENU_SESSION, MENU_APP_CONTROLLER, MENU_INFO_NETWORK } menu_kind_t;
typedef struct {
  menu_kind_t kind;
  int session;  // MENU_SESSION: index into sessions
} menu_item_t;
#define APP_MENU_MAX (APP_MAX_SESSIONS + 4)

typedef struct {
  session_t sessions[APP_MAX_SESSIONS];
  pending_t pending[APP_MAX_PENDING];
  view_t view;
  int focus_session;   // -1 none
  int focus_pending;   // valid when view == VIEW_PROMPT
  uint32_t held;       // buttons currently held (for chords like R2+✕)
  uint32_t seq;
  uint32_t decide_timeout_ms;
  uint32_t boot_ms;
  char token[48];      // required X-Tidbyt-Token when non-empty
  char transport[12];  // "sim" | "wifi" | "usb"
  uint32_t lightbar;   // last lightbar colour sent (0xRRGGBB), to avoid resending
  int menu_cursor;     // VIEW_MENU selection
  pad_state_t pad;     // latest controller state (shell keeps it fresh) for Diagnostics → Controller
  uint32_t pad_hz;     // controller reports/s
  char health_extra[768];  // shell-provided JSON object (e.g. heap, pad, link) reported as "device"; "" = none
  // Network, kept fresh by the shell. net_state "" = this build/sim has no WiFi (no NETWORK row, no IP shown).
  char net_state[12];  // "off" | "joining" | "up"
  char net_ip[16];     // dotted quad while up, else ""
  char net_host[32];   // mDNS name, e.g. "claude-tidbyt.local"
} app_t;

typedef enum { FX_REPLY, FX_PAD } fx_kind_t;
typedef struct {
  fx_kind_t kind;
  // FX_REPLY
  uint32_t req_id;
  int status;
  const char* content_type;
  char* body;      // malloc'd; owned by the list — call fx_free() after executing effects
  size_t body_len;
  // FX_PAD
  uint8_t r, g, b;
  uint16_t rumble_ms;
} fx_t;

#define FX_MAX 16
typedef struct {
  fx_t v[FX_MAX];
  int n;
} fx_list_t;

void app_init(app_t* app, uint32_t now_ms);
// Hook from POST /hooks (decide=false: status only, replies {} immediately) or
// POST /hooks/decide (decide=true: PermissionRequest / AskUserQuestion are parked).
void app_on_hook(app_t* app, const hook_t* h, const char* host, uint32_t req_id, bool decide, uint32_t now_ms,
                 fx_list_t* fx);
// One button went down; `held` = all buttons held at that moment (for chords).
void app_on_press(app_t* app, button_t b, uint32_t held, uint32_t now_ms, fx_list_t* fx);
void app_on_tick(app_t* app, uint32_t now_ms, fx_list_t* fx);
// The HTTP client behind a parked request went away (e.g. answered in the terminal).
void app_on_request_closed(app_t* app, uint32_t req_id, uint32_t now_ms, fx_list_t* fx);

// Forget every session; parked prompts are answered {} (the terminal asks instead). POST /api/v1/reset.
void app_clear(app_t* app, fx_list_t* fx);

// Permission prompt buttons, left to right; pending_t.cursor is the underlined one.
typedef enum { PB_NONE, PB_YES, PB_ALWAYS, PB_NO } perm_button_t;
int app_permission_buttons(const pending_t* p);
perm_button_t app_permission_button(const pending_t* p, int i);
// ALWAYS for a file edit is Claude Code's "accept edits for this session" (a setMode suggestion): label it EDITS.
bool app_always_is_accept_edits(const pending_t* p);

// Set (or clear, with "") the focus word of a session, found by Claude Code session_id on any machine;
// creates the session if the device hasn't seen it yet. Returns the session index, or -1.
int app_set_focus(app_t* app, const char* host, const char* session_id, const char* label, uint32_t now);

bool app_session_quiet(const session_t* s, uint32_t now);  // working, but no hook for APP_QUIET_MS

int app_menu_items(const app_t* app, menu_item_t* out, int max);  // sessions, then apps, then NETWORK (if any)
// Shell → app: WiFi state changed (state "off"/"joining"/"up", ip "" unless up). Logs transitions.
void app_set_network(app_t* app, const char* state, const char* ip, const char* host);
const char* app_view_name(view_t v);

void app_render(const app_t* app, fb_t* fb, uint32_t now_ms);
int app_session_count(const app_t* app);
int app_pending_count(const app_t* app);
const char* app_status_name(sess_status_t s);
void fx_push_reply(fx_list_t* fx, uint32_t req_id, int status, const char* content_type, char* body, size_t len);
void fx_free(fx_list_t* fx);  // frees reply bodies and empties the list
