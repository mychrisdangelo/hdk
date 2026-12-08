// App state + reducer. One owner (the app task / sim loop) calls app_* functions;
// they never block and report side effects through fx_list_t for the shell to execute.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/back_button.h"
#include "core/fx.h"
#include "core/hooks.h"
#include "core/input.h"
#include "core/padmap.h"
#include "core/ui/fb.h"
#include "core/snake.h"
#include "core/lander.h"
#include "core/dustrun.h"
#include "core/prism.h"
#include "core/digdash.h"
#include "core/puck.h"
#include "core/screensaver.h"

#define APP_MAX_SESSIONS 12
#define APP_MAX_PENDING 8
// DONE · NEXT? polls (POST /hooks/next, an asyncRewake Stop hook long-polling for a reply). Their own table, so
// idle sessions can never take a permission prompt's slot. Each holds a socket for up to APP_POLL_TIMEOUT_MS; on
// device WiFi 8 prompts + 3 polls = 11 of the 13 sockets, leaving 2 for status hooks and the API. A 4th finished
// session releases the oldest poll ("nothing": that session just shows DONE, no NEXT?).
#define APP_MAX_POLLS 3
#define APP_POLL_TIMEOUT_MS 3500000u  // < the hook's curl -m 3600: the device always answers first
#define APP_VERSION "0.4.0-wifi"
#define APP_DEFAULT_DECIDE_TIMEOUT_MS 240000u  // < hook timeout (300s) so we always answer first
// A working session with no hook for this long may be gone (bridge stopped, WiFi dropped, laptop asleep) or
// just busy in one long step: the screen says "NO NEWS" instead of pretending it's still spinning.
#define APP_QUIET_MS 180000u
// A turn that ended on an API error (StopFailure) shows the error in red on the session for this long.
#define APP_ERROR_SHOW_MS 60000u
#define APP_MAX_AGENTS 8          // running subagents tracked by agent_id per session (more still count)
// /clear ends a session and starts a new one in the same terminal: a SessionStart(source=clear) from the same
// machine + project this soon after SessionEnd(reason=clear) inherits the focus word.
#define APP_HANDOFF_MS 10000u

enum { STOP_NONE, STOP_DONE, STOP_TOO_LATE };
#define APP_FOCUS_MAX 16
#define APP_CLIENT_NAME_MAX 23  // a computer's name (client_t.name - 1): rename from the page or the Tidbyt
#define CLIENT_USED_HOOKS 1u    // its key came with Claude Code hooks (/hooks…)
#define CLIENT_USED_PAGE 2u     // its key came with the web page's own calls (/api/…)
#define CLIENT_VIA_HTTP 4u      // its key came over plain HTTP on the LAN since restart (readable by anyone on the WiFi)
#define CLIENT_VIA_HTTPS 8u     // its key came over HTTPS (the Tidbyt's own key, pinned by its hooks)
#define APP_NAME_EDIT_MAX (APP_CLIENT_NAME_MAX > APP_FOCUS_MAX ? APP_CLIENT_NAME_MAX : APP_FOCUS_MAX)
// READ view (△ on a session's screen): Claude's latest words in big letters, full screen.
#define APP_SAID_MAX 256        // cleaned text kept per session (ASCII the panel font can draw)
#define APP_READ_HOLD_START_MS 2000  // READ: the first rows hold still this long before scrolling up (each lap)
#define APP_READ_HOLD_END_MS 3000    // and the last rows this long before it starts over
#define APP_READ_SLIDE_MS 500        // new words slide down into place and fade in
typedef enum { SAID_NONE, SAID_CLAUDE, SAID_YOU } said_by_t;
#define APP_SAY_MAX 200            // a note queued for Claude from the Tidbyt (bytes)
#define APP_MODE_ASK_MS 30000u     // a forced ask's PermissionRequest must come within this to be answered at once
#define APP_SCAN_MAX 12
#define APP_MAX_CLIENTS 8       // computers approved on the controller (per-computer tokens)
#define APP_PAIR_TTL_MS 60000u  // a connect request waits this long for ✕ / ○
#define APP_PAIR_COOLDOWN_MS 10000u  // after ○ (no), new requests are refused this long

// A computer you approved on the controller. Saved by the shell (NVS) via FX_CLIENTS_SAVE.
typedef struct {
  bool used;
  char name[24];   // what the computer called itself ("Chriss-MacBook-Air")
  char token[33];  // its own X-Tidbyt-Token (32 hex). Never logged, never on the status page.
  uint32_t seq;    // approval order (oldest is replaced when the list is full)
} client_t;

// HTTPS facts (app_t.tls). pin = base64 SHA-256 of the public key's DER SubjectPublicKeyInfo (what curl pins).
typedef struct {
  bool on;              // the HTTPS server is serving (key loaded)
  bool https_only;      // refuse tokens + pairing over plain HTTP from the LAN (USB and the setup network unaffected)
  bool rotating;        // a new key is being made (HTTPS restarts with it)
  uint16_t port;        // 443
  char pin[45];         // "" = no key (sim without --tls-pin, or the key failed)
  uint32_t key_gen_ms;  // how long this key took to make (0 = loaded from NVS)
  uint32_t key_serial;  // 1, 2, …: bumped by each rotation (the certificate's serial)
  // stats since boot (device; the sim's TLS front leaves them 0)
  uint32_t handshakes, handshake_fail, hs_us_last, hs_us_max, hs_us_avg;
  uint32_t sessions_now, sessions_max;
  uint32_t sess_internal_max;  // what one TLS session holds, worst seen (B, device-measured at close)
  uint32_t sess_psram_max;
  uint32_t stack_free_min;     // the HTTPS task's stack never went below this (B)
  uint16_t http_sockets, https_sockets;  // the socket split (chosen at boot from https_only)
} tls_info_t;

typedef enum { PAIR_NONE, PAIR_WAITING, PAIR_APPROVED, PAIR_DENIED, PAIR_EXPIRED } pair_state_t;
typedef struct {     // the one connect request in flight
  pair_state_t state;
  char id[17];       // what the computer polls with (16 hex)
  char name[24];
  char code[5];      // 4 digits shown on the Tidbyt and on the computer, to match ("" = pinned, not revealed yet)
  char token[33];    // made on ✕; handed over once on the next poll
  // Pinned pairing over HTTPS (core/pairing.h): the computer committed to its nonce (commit = SHA-256 of it) before
  // seeing ours; the code is then derived from the Tidbyt's key pin + both nonces, so a machine in the middle (with
  // its own key) can't make the two screens show the same code except by a 1-in-10000 guess.
  bool pinned;
  char commit[65];   // hex SHA-256 of the computer's nonce (pinned only)
  char nonce[33];    // the Tidbyt's nonce (pinned only)
  uint32_t deadline; // waiting → expired; approved/denied/expired → forgotten
  uint32_t cooldown_until;
} pair_req_t;
typedef enum { SESS_IDLE, SESS_THINKING, SESS_TOOL, SESS_NEEDS_YOU, SESS_DONE } sess_status_t;

typedef struct {
  bool used;
  char host[20];        // machine label (X-Tidbyt-Host header), "local" if absent
  char id[48];          // Claude Code session_id
  char project[24];     // basename(cwd)
  sess_status_t status;
  char tool[24];
  char detail[160];     // what it's doing / last message
  uint16_t subagents;   // running subagents = n_agents + agents_anon (SubagentStart … SubagentStop)
  uint8_t n_agents;     // tracked by agent_id: a resume / teammate message doesn't count twice, a stop we never
  uint32_t agent_ids[APP_MAX_AGENTS];  // saw start (internal agents, /btw) doesn't count down. FNV-1a of agent_id
  uint8_t agents_anon;  // started with no agent_id (older Claude Code) or with the table full
  char error[20];       // StopFailure: "RATE LIMIT"…, shown in red for APP_ERROR_SHOW_MS after error_ms
  uint32_t error_ms;
  bool needs_terminal;  // NEEDS_YOU because the terminal is asking (Notification), not a prompt parked here
  uint8_t n_bg;         // background tasks by name (first HOOK_MAX_BG of bg_tasks), from Stop / SubagentStop
  hook_bg_task_t bg[HOOK_MAX_BG];
  char mode[20];        // Claude Code permission mode (last seen)
  int16_t bg_tasks;     // background tasks at last Stop; -1 unknown
  uint32_t turn_ms;     // when the current turn started (UserPromptSubmit), for the elapsed timer
  bool stop_requested;  // ○ pressed while working: the session's next hook answers "stop"
  uint8_t stop_outcome; // what happened to the last ○: STOP_NONE / STOP_DONE (Claude stopped) / STOP_TOO_LATE
  char focus[APP_FOCUS_MAX + 1];  // the session's NAME ("TESTS"), set by you (menu / web page / skill); replaces
                                  // the spinner word. Field keeps its old name; API "name" (older: "nickname", "focus").
  char branch[32];      // git branch (our SessionStart / UserPromptSubmit hook command adds it), "" unknown
  char title[64];       // Claude Code's own AI title for the session (from its transcript), "" unknown
  char cwd[96];         // working directory, for the web page's session details
  // READ view: the latest exchange in this session, cleaned for the panel font (core/claude/said.c). Both are
  // kept: your prompt doesn't wipe Claude's last reply (it stays until Claude says something new). app_t is in
  // PSRAM on the device (shell.c EXT_RAM_BSS_ATTR), so 2 x 256 B x APP_MAX_SESSIONS costs no internal RAM.
  char you[APP_SAID_MAX];   // your latest prompt
  uint32_t you_ms;          // when it changed
  char said[APP_SAID_MAX];  // Claude's latest words: narration between tool calls, or its final message
  uint32_t said_ms;         // when it changed (READ restarts from the part that changed, sliding it in)
  uint32_t said_key;        // fingerprint of Claude's latest text from any source: PreToolUse keeps repeating the
                            // transcript's last text until Claude writes something new (it may be last turn's)
  char mode_next[20];   // MODE picked in the PS menu, not yet applied: applied at Claude's next read-only tool step
                        // (forced ask → instant allow + setMode), or rides on the next YES to a permission prompt
  uint32_t mode_ask_ms; // the forced ask went out then: its PermissionRequest (same tool, within APP_MODE_ASK_MS)
  char mode_ask_tool[24];  // is answered at once. "" = no forced ask outstanding
  char say[APP_SAY_MAX + 1];  // a note for Claude queued on the Tidbyt (POST /api/v1/say): delivered once, at its
                              // next tool step (additionalContext) or, when it's done, as the DONE · NEXT? reply
  uint32_t created_ms, updated_ms;
} session_t;

typedef enum { PEND_PERMISSION, PEND_QUESTION } pend_kind_t;

// Quick replies offered when Claude finishes (DONE · NEXT?, a poll). instruction NULL = nothing, Claude stays done.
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
  char summary[96];        // Claude's short description ("Run unit tests"); the real command stays in detail
  char* tool_input_json;   // owned
  char* suggestions_json;  // owned, may be NULL
  bool echo_input;         // allow must carry updatedInput = tool_input_json (ExitPlanMode), which is untrimmed
  int n_questions;
  hook_question_t questions[HOOK_MAX_QUESTIONS];
  uint8_t chosen[HOOK_MAX_QUESTIONS];  // bitmask of options per question
  uint8_t q_index, cursor;             // UI progress through questions
  uint32_t created_ms, deadline_ms;
  uint32_t seq;                         // arrival order
} pending_t;

// A finished session's Stop poll (POST /hooks/next): held open until you pick a quick reply (the answer is the
// text that wakes Claude), or released with an empty answer (you typed in the terminal, a newer Stop, the session
// or computer went away, the deadline). Never opens by itself: ✕ on the session's home screen does.
typedef struct {
  bool used;
  uint32_t req_id;
  int session;
  uint8_t cursor;       // quick reply under the cursor
  uint32_t created_ms, deadline_ms;
  uint32_t seq;
} poll_t;

// VIEW_HOME = the focused session (terminal-style). VIEW_MENU = PS button: sessions + apps list.
// VIEW_SETUP = WiFi setup: the Tidbyt's own network + password + address in big text (§4c).
// VIEW_STOP = "STOP CLAUDE?" confirm (✕ on a working session); ○ is always "back", never stop.
typedef enum { VIEW_HOME, VIEW_PROMPT, VIEW_MENU, VIEW_DIAG, VIEW_SETUP, VIEW_STOP, VIEW_SNAKE, VIEW_PAIR, VIEW_NET, VIEW_BOOT, VIEW_COMPUTERS, VIEW_PADSET, VIEW_LANDER, VIEW_DUSTRUN, VIEW_NEXT, VIEW_SAVER, VIEW_WIFI_PICK, VIEW_WIFI_KEYS, VIEW_ABOUT, VIEW_PRISM, VIEW_NAME_KEYS, VIEW_NAME_LIST, VIEW_SETTINGS, VIEW_DIGDASH, VIEW_PUCK } view_t;  // VIEW_BOOT: power-on pairing window; VIEW_COMPUTERS: approved computers; VIEW_PADSET: controller settings; VIEW_LANDER / VIEW_DUSTRUN: the games; VIEW_NEXT: DONE - NEXT? replies

// The PS menu is a stack of levels (core/menu.c). Top (HOME): every Claude session is a row, then the apps.
// ✕ on a session drills into its submenu (OPEN · STOP · MODE · NAME); MODE and NAME (MENU_LEVEL_WORD) drill once more.
// ✕ = choose / drill down, ○ = up one level (from the top: back to the screen you came from).
typedef enum {
  MENU_NONE = -1,
  // top level
  MENU_SESSION, MENU_APP_CONTROLLER, MENU_APP_PAIR, MENU_APP_SNAKE, MENU_APP_COMPUTERS, MENU_INFO_NETWORK, MENU_APP_PADSET,
  MENU_APP_LANDER, MENU_APP_DUSTRUN, MENU_APP_PRISM, MENU_APP_SAVER, MENU_APP_ABOUT, MENU_APP_SETTINGS, MENU_APP_DIGDASH, MENU_APP_PUCK,
  // a session's submenu
  MENU_SESSION_OPEN, MENU_SESSION_OPEN_BIG /* straight into READ */, MENU_SESSION_STOP, MENU_SESSION_MODE,
  MENU_SESSION_WORD,
  // MODE / WORD pickers (arg = index into the list)
  MENU_MODE_PICK, MENU_WORD_PICK,
  // NAME level: open the letter keyboard / the suggested names (apps/name_pick.c)
  MENU_WORD_TYPE, MENU_WORD_LIST,
  // NETWORK's submenu (core/apps/network.c): how this Tidbyt is reachable + WiFi on/off, set up, forget
  MENU_NET_STATUS, MENU_NET_WIFI, MENU_NET_CHOOSE, MENU_NET_SETUP, MENU_NET_FORGET,
  // FORGET WIFI? confirm
  MENU_FORGET_NO, MENU_FORGET_YES,
} menu_kind_t;
typedef struct {
  menu_kind_t kind;
  int session;  // the session this row is about (-1: none)
  int arg;      // MENU_MODE_PICK / MENU_WORD_PICK: which entry
} menu_item_t;
typedef enum { MENU_LEVEL_HOME, MENU_LEVEL_SESSION, MENU_LEVEL_MODE, MENU_LEVEL_WORD, MENU_LEVEL_NETWORK, MENU_LEVEL_FORGET } menu_level_kind_t;
typedef struct {     // a parent level, saved while you're in a submenu
  uint8_t kind;      // menu_level_kind_t
  int8_t session;    // SESSION / MODE / WORD levels: whose
  int cursor, sel_at;
  menu_item_t sel;
} menu_level_t;
#define APP_MENU_DEPTH 3                  // HOME → session → MODE / WORD · HOME → NETWORK → FORGET WIFI?
// ABOUT: hardware facts only the shell can read (device: shell.c update_health; sim: sim_main). known = false in
// unit tests and anything that never set it: the About app shows "-" for those lines.
typedef struct {
  bool known;
  char mac[18];               // "24:4C:AB:E2:23:74" (WiFi station MAC: the unit id is its last 4 digits)
  uint32_t heap_internal, heap_min_internal, heap_psram;  // bytes free (min: lowest since boot)
  uint32_t stack_free;        // core (shell) task: bytes never used
  uint32_t frames, frames_late;  // rendered frames / frame slots missed since boot
  uint32_t flash_size;        // bytes, the whole flash chip
  uint32_t app_size, app_slot;   // bytes: this firmware image / the partition it runs from
} device_info_t;
#define APP_TIDBYT_NAME_MAX 12  // unit Tidbyt name length (app_set_tidbyt_name)
#define APP_MENU_MAX (APP_MAX_SESSIONS + 13)  // the longest level: sessions + the apps (apps/registry.c)

typedef struct {
  session_t sessions[APP_MAX_SESSIONS];
  struct {              // the session /clear just ended (claude/sessions.c): its successor inherits these
    bool used;
    char host[20], project[24], focus[APP_FOCUS_MAX + 1];
    uint32_t at;
  } handoff;
  pending_t pending[APP_MAX_PENDING];
  poll_t polls[APP_MAX_POLLS];  // DONE · NEXT? (claude/prompts.c)
  int focus_poll;               // valid when view == VIEW_NEXT
  view_t view;
  int focus_session;   // -1 none
  int focus_pending;   // valid when view == VIEW_PROMPT
  uint32_t held;       // buttons currently held (for chords like R2+✕)
  // The web page's Remote (POST /api/v1/input {"action":"down"|"hold"|"up"}): roles held from the page. The page
  // re-sends "hold" while a button stays down; without it they let go by themselves at remote_until (a closed tab
  // or a lost link never leaves a game's thrust stuck on).
  uint32_t remote_held;
  uint32_t remote_until;
  uint32_t seq;
  uint32_t decide_timeout_ms;
  uint32_t boot_ms;
  char token[48];      // required X-Tidbyt-Token when non-empty
  char transport[12];  // "sim" | "wifi" | "usb"
  uint32_t lightbar;   // last lightbar colour sent (0xRRGGBB), to avoid resending
  // PS menu (core/menu.c). The level on screen is menu_level/menu_session/menu_cursor/menu_sel; its parents are
  // in menu_stack[0..menu_depth).
  int menu_cursor;     // VIEW_MENU selection (row index) on the level on screen
  menu_item_t menu_sel;  // …and WHICH item that was, so rows appearing/vanishing (sessions, STOP) don't move it
  int menu_sel_at;     // menu_cursor when menu_sel was taken (-1 none): differs → cursor was set directly
  uint8_t menu_level;  // menu_level_kind_t on screen
  int8_t menu_session; // its session (SESSION / MODE / WORD levels)
  uint8_t menu_depth;  // parents in menu_stack
  menu_level_t menu_stack[APP_MENU_DEPTH];
  view_t menu_from;    // the screen PS / ○ opened the menu from: ○ on the top level goes back there
  snake_t snake;       // the SNAKE app (PS menu)
  lander_t lander;     // the LANDER app (PS menu)
  dustrun_t dustrun;   // the DUSTRUN app (PS menu)
  prism_t prism;       // the PRISM app (PS menu)
  digdash_t digdash;   // the DIGDASH app (PS menu)
  puck_t puck;         // HOCKEY (two players: app->pad2, or the computer)
  saver_t saver;       // the SCREENSAVER app (PS menu)
  // SETTINGS (core/settings.h, apps/settings_app.c): brightness, colour gains, idle screensaver / screen off,
  // READ text speed (set.text_speed: READ's ↑/↓ changes the same value), rumble. The shell loads them at boot
  // (app_settings_loaded) and applies + saves every change (FX_SETTINGS).
  settings_t set;
  struct {
    uint8_t cursor;         // the selected row on the SETTINGS list
    uint8_t page;           // 0 the list · 1 colour balance (test pattern + R/G/B)
    uint8_t channel;        // colour balance: the selected colour (0 r · 1 g · 2 b)
    uint32_t preview_until; // the web page is adjusting colours: show the test pattern until then (0 = no)
    uint32_t reset_armed;   // DEFAULTS row: ✕ once arms it ("SURE?"), ✕ again before this time restores (0 = not armed)
  } setui;
  // Idle (apps/settings_app.c): the last press (controller or web remote); the screensaver it started by itself
  // (any press or new activity returns to `saver_from`); the panel dark after set.off_after idle minutes.
  uint32_t last_input_ms;
  bool saver_auto;
  view_t saver_from;
  bool dark;
  uint32_t idle_mark;  // when the screensaver / screen off started: Claude activity after it wakes the screen
  // NAME a session on the Tidbyt (apps/name_pick.c): VIEW_NAME_KEYS types one letter by letter, VIEW_NAME_LIST
  // picks one of the suggested names (core/names.h). Which session by id (its slot could be reused meanwhile).
  struct {
    char host[sizeof(((session_t*)0)->host)], id[sizeof(((session_t*)0)->id)];
    char buf[APP_NAME_EDIT_MAX + 1];  // the keyboard's name so far
    uint8_t len, kx, ky;
    uint8_t max;                  // longest name for what is being named (APP_FOCUS_MAX / APP_CLIENT_NAME_MAX)
    bool computer;                // naming a computer (PS → COMPUTERS → □ RENAME), not a session
    int8_t client;                // …that computer's slot, and its approval number (the slot could be reused meanwhile)
    uint32_t client_seq;
    bool typed;                   // a key was pressed since the keyboard opened (the hint gives way to the name)
    int16_t pick;                 // VIEW_NAME_LIST: index into NAME_SUGGESTIONS
  } name_edit;
  uint32_t now_ms;     // last time the shell gave us (seeds games)
  // READ view: △ on a session's screen. A way of looking at HOME (not a view of its own), so prompts, the menu and
  // ○ from apps come back to it. ○ / △ turn it off. read_since restarts the scroll when you open it or change session.
  bool read_mode;
  uint32_t read_since;
  char hint[32];       // short on-screen tip until hint_until
  uint32_t hint_until;
  char pad_name[32];   // connected controller's name ("" = none); shell keeps it fresh
  uint32_t pair_since; // VIEW_PAIR: when searching started
  uint32_t boot_until; // VIEW_BOOT ends then (or when a controller connects / presses)
  uint32_t boot_window_ms;  // the power-on window's length (for the countdown bar)
  bool forget_armed;   // VIEW_PAIR: △ pressed once; △ again forgets every controller
  uint32_t forgot_at;  // when pairings were last forgotten (screen confirms for a few seconds)
  // PAIR CONTROLLER started from the web page (POST /api/v1/controller/pair). Nobody may be at the Tidbyt, so a
  // web-started search closes itself: a few seconds after a controller connects, or after APP_PAIR_WEB_MS.
  uint32_t pair_web_until;   // 0 = this search wasn't started from the page
  uint32_t pair_close_at;    // 0 = none; else close the pairing screen then (a controller connected)
  bool pair_was_connected;   // a controller was connected at the last tick while searching (to see a new one)
  bool pair_outcome;         // this search already has an outcome (leaving doesn't overwrite it)
  uint8_t pair_result;       // pair_result_t: how the last search ended (for the page)
  uint32_t pair_result_at;
  char pair_result_name[32]; // the controller that connected
  char pad_found[24];        // shell: last controller seen while searching ("" = none yet)
  uint32_t pad_gap_ms;       // shell: worst gap between controller reports, last window
  client_t clients[APP_MAX_CLIENTS];  // approved computers (shell loads them at boot)
  uint32_t client_seen[APP_MAX_CLIENTS];  // RAM only (not in the NVS blob): last request with its token, ms; 0 = not since boot
  // RAM only, since boot (pair_touch): what each computer used its key for (CLIENT_USED_*), and the X-Tidbyt-Host its
  // Claude Code hooks send. The NVS blob stays client_t[] unchanged (a size change would drop every saved computer).
  uint8_t client_used[APP_MAX_CLIENTS];
  char client_host[APP_MAX_CLIENTS][24];
  uint32_t client_seq;
  pair_req_t pair;     // connect request in flight (drawn on top of everything while waiting)
  int computers_cursor;  // VIEW_COMPUTERS selection
  bool computers_armed;  // VIEW_COMPUTERS: △ once; △ again removes the selected computer
  uint32_t (*rng)(void);  // shell's random source (esp_random / arc4random); NULL = weak fallback (tests)
  pad_state_t pad;     // latest controller state (shell keeps it fresh) for Diagnostics → Controller
  // PLAYER 2: a second controller (the shell keeps it fresh). Its presses reach only apps with press2 (two-player
  // games): it can never answer Claude or drive the menus. The web Remote / API can stand in ({"player": 2}).
  pad_state_t pad2;
  char pad2_name[24];
  uint32_t remote2_held, remote2_until;
  // Face-button layout per controller kind (face_layout_t), CONTROLLER SETTINGS app; the shell loads the saved
  // ones at boot (app_set_face_layout) and saves changes (FX_PAD_LAYOUT). Defaults: padmap_default_layout().
  uint8_t face_layout[PAD_KIND_COUNT];
  uint8_t display_order;  // this unit's LED panel wiring: DISPLAY_ORDERS index (0 = rgb); shell loads it from NVS
  uint32_t pad_hz;     // controller reports/s
  char health_extra[2048];  // shell-provided JSON object (e.g. heap, pad, link) reported as "device"; "" = none
  // Network, kept fresh by the shell. net_state "" = this build/sim has no WiFi (no NETWORK row, no IP shown).
  char net_state[12];  // "off" | "joining" | "up" | "setup" (the Tidbyt's own setup network is on)
  char net_ip[16];     // dotted quad while up, else ""
  char net_host[40];   // this unit's own mDNS name, e.g. "claude-tidbyt-2374.local" (unique: use it in hooks)
  char net_alias[32];  // "claude-tidbyt.local" while this unit also holds the friendly name, else ""
  bool net_alias_taken;  // another Tidbyt on the network answers claude-tidbyt.local (mDNS probe lost)
  bool wifi_enabled;   // WIFI ON/OFF in NETWORK (NVS on the device); off = USB only, radio free for Bluetooth
  // This unit's identity: the last 4 hex digits of its MAC (like the setup network CLAUDE-TIDBYT-2374).
  // "" = unknown (tests, plain sim). app_set_unit fills the derived names.
  char unit_id[8];     // "2374"
  char unit_name[20];  // "TIDBYT 2374" (just "TIDBYT" when unknown)
  // WiFi setup (§4c). The password typed on the setup page is never stored here: it goes straight to an
  // FX_WIFI effect and the shell's network code (NVS), and is never logged or returned.
  char wifi_ssid[33];  // network the Tidbyt is set up to join ("" = none saved)
  char setup_ssid[33]; // the Tidbyt's own setup network, e.g. "CLAUDE-TIDBYT-2374"
  char setup_pass[20]; // its password (shown on screen: seeing it = permission)
  char setup_ip[16];   // "192.168.4.1"
  char join_state[12]; // "" | "joining" | "ok" | "failed"
  uint32_t setup_since;  // when the setup network came up, or the last join attempt (setup auto-cancel clock)
  bool setup_pad_off;    // WiFi setup: the user turned the controller off (phone couldn't see the network)
  char join_ssid[33];  // network being tried / last tried
  int n_scan;
  struct {
    char ssid[33];
    int8_t rssi;
    bool secure;
  } scan[APP_SCAN_MAX];
  // CHOOSE WIFI on the Tidbyt itself (core/apps/wifi_pick.c): pick a scanned network, type its password with the
  // controller. The controller stays connected (no setup network). The password lives here only while typing.
  struct {
    int cursor;           // row in scan[]
    uint32_t scan_at;     // when the last scan was asked for
    char ssid[33];        // the network picked
    bool secure;
    bool joined_here;     // a join started from this screen (show its progress)
    char pw[64];          // the password being typed (never logged; wiped on leave / success)
    uint8_t pw_len;
    uint8_t page, kx, ky; // keyboard page and key under the cursor
    bool show;            // △: show the typed password instead of dots
    uint32_t typed_at;    // the last character shows for a moment before it turns into a dot
  } wpick;
  // ABOUT app (PS menu): which page is on screen, and what the shell knows about the hardware.
  int about_page;
  device_info_t dev;
  // Optional Tidbyt name for this unit ("DESK"), to tell Tidbyts apart; "" = none (shown as unit_name). Set from the
  // web page (POST /api/v1/tidbyt_name, token), saved by the shell (FX_TIDBYT_NAME → NVS "ctunit"/"name").
  char tidbyt_name[APP_TIDBYT_NAME_MAX + 1];
  // The back button (core/back_button.h, core/reset_screen.c): what it shows on top of everything, and the GPIO
  // press detector the shell feeds.
  struct {
    uint8_t screen;   // RST_SCREEN_*
    uint32_t until;   // the screen goes away then
    rb_gpio_t gpio;
    bool gpio_ready;  // rb_gpio_init done (on the first sample)
  } rst;
  // HTTPS (platform/esp32/tls_key.c + http_wifi.c): the Tidbyt's own EC P-256 key, made on first boot and kept in
  // NVS; hooks pin its public key (curl --pinnedpubkey sha256//<pin>). The shell fills the key facts and the stats;
  // the core owns https_only (saved by the shell: FX_TLS, NVS "cttls"/"only") and uses the pin for pairing codes.
  tls_info_t tls;
} app_t;
typedef enum { RST_SCREEN_NONE, RST_SCREEN_HOLD, RST_SCREEN_FORGOT, RST_SCREEN_CONFIRM, RST_SCREEN_RESETTING, RST_SCREEN_DONE } rst_screen_t;

void app_init(app_t* app, uint32_t now_ms);
// Hook from POST /hooks (decide=false: status only, replies {} immediately) or
// POST /hooks/decide (decide=true: PermissionRequest / AskUserQuestion are parked).
void app_on_hook(app_t* app, const hook_t* h, const char* host, uint32_t req_id, bool decide, uint32_t now_ms,
                 fx_list_t* fx);
// POST /hooks/next: a Stop hook (asyncRewake) asking "anything next?". Held as the session's DONE · NEXT? poll;
// answered text/plain: the picked reply (the hook prints it and exits 2 → Claude wakes with it), or "" (nothing).
void app_on_next_poll(app_t* app, const hook_t* h, const char* host, uint32_t req_id, uint32_t now_ms, fx_list_t* fx);
// One button went down; `held` = all buttons held at that moment (for chords). Buttons are ROLES
// (BTN_CROSS = confirm, BTN_CIRCLE = back...): the API / simulator keyboard call this directly.
void app_on_press(app_t* app, button_t b, uint32_t held, uint32_t now_ms, fx_list_t* fx);
// Roles held right now: the controller's (through its face layout) plus the web Remote's (until they time out).
// Games read this for hold-to-thrust / drive (core/app.c).
#define APP_REMOTE_HOLD_MS 900u  // the page refreshes a held button every ~250 ms
uint32_t app_held_roles(const app_t* app, uint32_t now);
// A physical controller press: `raw`/`raw_held` by position as pad.c reports them, from a controller of `kind`.
// Mapped to roles with that kind's face layout (core/padmap.h), then app_on_press. The kind travels with the
// press (not just app->pad) so that several controllers can later each be bound to a Claude session.
void app_on_pad_press(app_t* app, pad_kind_t kind, uint32_t raw, uint32_t raw_held, uint32_t now_ms, fx_list_t* fx);
// Controller kind the screen labels follow: the connected (or last connected) controller's.
pad_kind_t app_pad_kind(const app_t* app);
face_layout_t app_face_layout(const app_t* app, pad_kind_t kind);
// The button for a role on the controller in use (last connected; PS when none ever was), for text outside
// the LEDs (web page, connect script): "✕" "○" "△" "□" on PlayStation, "A" "B" "X" "Y" on Nintendo, …
const char* app_button_label(const app_t* app, button_t role);
// Shell → app: the controller's latest state (every frame on the device), its Bluetooth name and reports/s.
// Screens and the power-on window read it; logs connects / disconnects / kind changes.
void app_set_pad(app_t* app, const pad_state_t* st, const char* name, uint32_t report_hz);
// Shell → app: the SECOND controller (player 2); st->connected false when there's none.
void app_set_pad2(app_t* app, const pad_state_t* st, const char* name);
// A button went down on player 2's controller (raw, by position): roles through ITS kind + layout, then the
// on-screen app's press2 (two-player games); everything else ignores player 2.
void app_on_pad2_press(app_t* app, pad_kind_t kind, uint32_t raw, uint32_t raw_held, uint32_t now_ms, fx_list_t* fx);
// Player 2's held roles (its controller, or the web Remote's press-and-hold for player 2).
uint32_t app_held2_roles(const app_t* app, uint32_t now);
bool app_has_player2(const app_t* app);  // a second controller is connected
// Shell: link details the page shows (worst report gap, the name of a controller seen while searching).
void app_set_pad_link(app_t* app, uint32_t gap_ms, const char* found);

// Controller pairing from the web page (core/apps/pair_controller.c). Return an HTTP status; *err says why not.
typedef enum { PAIR_RES_NONE, PAIR_RES_CONNECTED, PAIR_RES_TIMED_OUT, PAIR_RES_STOPPED, PAIR_RES_CLOSED } pair_result_t;
#define APP_PAIR_WEB_MS 180000u          // a web-started search gives up after 3 minutes
#define APP_PAIR_WEB_CLOSE_MS 4000u      // ...and closes this long after a controller connects
#define APP_PAIR_FORGET_GUARD_MS 15000u  // forgetting again this soon is refused (a double click, a retry loop)
int app_controller_pair(app_t* app, bool forget, uint32_t now, fx_list_t* fx, const char** err);
int app_controller_pair_stop(app_t* app, uint32_t now, fx_list_t* fx, const char** err);
const char* app_pair_state_id(const app_t* app);  // "searching" | "connected" | "timed_out" | "stopped" | "closed" | "idle"
int app_pair_how_to_count(void);
const char* app_pair_how_to(int i, pad_kind_t* kind);  // the pairing screen's instructions (one source for the page)
// Shell → app at boot: a saved face layout for a kind (no effect emitted).
void app_set_face_layout(app_t* app, pad_kind_t kind, face_layout_t layout);
void app_on_tick(app_t* app, uint32_t now_ms, fx_list_t* fx);
// The web page's YES / NO on a waiting permission prompt (by its seq). Returns false if there is no such
// permission prompt (answered already, or a question / quick reply: those stay on the controller).
bool app_answer_permission(app_t* app, uint32_t seq, bool allow, uint32_t now_ms, fx_list_t* fx);
// Power-on pairing window (device only; the Tidbyt has no button, so restarting it = "pair a controller"):
// searches for `ms`, ending early when a controller connects. show = the PAIR? countdown screen (only for a
// Tidbyt that has never paired); otherwise the normal screen and the search runs quietly in the background.
void app_boot_window(app_t* app, uint32_t now_ms, uint32_t ms, bool show);
bool app_boot_searching(const app_t* app, uint32_t now_ms);  // power-on window still open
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
// SAY: queue a note for a Claude session (POST /api/v1/say). Delivered once: at its next tool step as
// additionalContext, or at once as the NEXT? reply when the session is done and waiting. "" clears it. Returns
// the session index, -1 unknown session.
int app_say(app_t* app, const char* session_id, const char* text, uint32_t now, fx_list_t* fx);

bool app_session_quiet(const session_t* s, uint32_t now);  // working, but no hook for APP_QUIET_MS

// Rows of the menu level on screen (top: sessions, then apps; a session: OPEN, STOP while working, MODE, WORD).
int app_menu_items(const app_t* app, menu_item_t* out, int max);
// The selected row in `items`: follows the selected item if rows moved under it, else the (clamped) cursor.
int app_menu_resolve(const app_t* app, const menu_item_t* items, int n);
// Where you are in the menu: "home", then "session:<project>", then "mode" / "nickname". Returns the depth (≥1);
// fills out[0..depth) up to max entries of `len` chars each. For /api/v1/state "menu_path".
int app_menu_path(const app_t* app, char (*out)[32], int max);
// The permission modes MODE offers, as Claude Code names them ("default", "acceptEdits", "plan"), and labels.
int app_modes(const char* const** ids, const char* const** labels);
// Shell → app: WiFi state changed (state "off"/"joining"/"up", ip "" unless up). Logs transitions.
void app_set_network(app_t* app, const char* state, const char* ip, const char* host);
// Shell → app: WiFi setup details (own network name/password/IP, saved network, join progress).
void app_set_setup(app_t* app, const char* setup_ssid, const char* setup_pass, const char* setup_ip,
                   const char* wifi_ssid, const char* join_state, const char* join_ssid);
// Shell → app: networks found by the last scan (setup page list). n ≤ APP_SCAN_MAX.
void app_set_scan(app_t* app, int n, const char* const* ssid, const int8_t* rssi, const bool* secure);
// Start / stop WiFi setup (menu NETWORK ✕, ○ on the setup screen). Emits FX_WIFI.
void app_wifi_setup(app_t* app, bool on, fx_list_t* fx);
// The controller is off while the setup network is up (one radio), so setup can't be cancelled with it: setup
// closes by itself after APP_SETUP_IDLE_MS without a join attempt, and Bluetooth comes back.
#define APP_SETUP_IDLE_MS (5u * 60u * 1000u)
void app_wifi_setup_tick(app_t* app, uint32_t now, fx_list_t* fx);
uint32_t app_setup_left_ms(const app_t* app, uint32_t now);
// WiFi setup keeps the controller (the device quiets its Bluetooth link instead). If a phone still can't find the
// setup network, the setup screen's □ turns the controller off for the rest of setup; this reads that choice.
bool app_setup_pad_off(const app_t* app);  // until setup closes by itself (0 = not counting)
// Setup page: join this network. Emits FX_WIFI(WIFI_JOIN) with the password (not kept in app_t).
void app_wifi_join(app_t* app, const char* ssid, const char* password, fx_list_t* fx);
const char* app_view_name(view_t v);

// ---- unit identity + connection mode (core/apps/network.c)
// Shell → app at boot: this unit's id (4 hex digits of its MAC). Fills unit_id / unit_name.
void app_set_unit(app_t* app, const char* id);
// Shell → app: the friendly name claude-tidbyt.local — alias = "claude-tidbyt.local" while this unit holds it,
// "" otherwise; taken = another Tidbyt holds it (mDNS conflict lost).
void app_set_net_alias(app_t* app, const char* alias, bool taken);
// Shell → app: the saved WIFI ON/OFF setting.
void app_set_wifi_enabled(app_t* app, bool on);
// NETWORK menu: WIFI ON / OFF (FX_WIFI WIFI_ON / WIFI_OFF; the shell saves it) and FORGET WIFI (WIFI_FORGET).
void app_wifi_enable(app_t* app, bool on, fx_list_t* fx);
void app_wifi_forget(app_t* app, fx_list_t* fx);
// How computers reach this Tidbyt right now — one mode, shown on the NETWORK screens and the web page:
//   NONE  this build has no WiFi (the plain simulator: direct HTTP)
//   WIFI  WiFi on with a saved network (up, or connecting): open to computers on that network
//   USB   WiFi off or never set up: only the Mac on the USB cable (bridge), for debugging
//   SETUP the Tidbyt's own setup network is on
void app_set_device_info(app_t* app, const device_info_t* d);
// Build identity: version (APP_VERSION), git commit ("fd07244", "+" when built with uncommitted changes) and when it
// was built. Commit/date come from a header generated at build time (extra_scripts/version.py); "-" otherwise (unit tests).
const char* app_build_commit(void);
const char* app_build_date(void);
// Tidbyt name: upper-cased, A-Z 0-9 space - . only, at most APP_TIDBYT_NAME_MAX; "" clears. Returns false (and changes
// nothing) when it has other characters or is too long.
bool app_set_tidbyt_name(app_t* app, const char* nick);
// SETTINGS (apps/settings_app.c): the shell hands over what it loaded from NVS at boot; rumble goes through
// app_rumble_ms (0 while RUMBLE is off) before it reaches the controller. Screen: "on" | "saver" (started by
// itself, idle) | "dark" (SCREEN OFF AFTER).
void app_settings_loaded(app_t* app, const settings_t* s);
uint16_t app_rumble_ms(const app_t* app, uint16_t ms);
const char* app_screen_state(const app_t* app);
bool app_screen_dark(const app_t* app);
// "DESK (TIDBYT 2374)" with a Tidbyt name, else "TIDBYT 2374".
void app_unit_label(const app_t* app, char* out, size_t n);
typedef enum { NET_MODE_NONE, NET_MODE_WIFI, NET_MODE_USB, NET_MODE_SETUP } net_mode_t;
net_mode_t app_net_mode(const app_t* app);
const char* app_net_mode_id(net_mode_t m);  // "none" / "wifi" / "usb" / "setup"
// The mode in words: title ("WiFi", "USB only", "Setting up WiFi", "Simulator") and detail
// ("HomeNet · open to computers on this network"), parts joined with `sep` (" · " on the web, " - " on the LEDs).
void app_net_mode_text(const app_t* app, const char* sep, char* title, size_t tn, char* detail, size_t dn);

void app_render(const app_t* app, fb_t* fb, uint32_t now_ms);
// The back button. The shell either feeds the GPIO level every loop (app_back_button_sample) or, for the restart
// path, hands over rb_on_boot's answer once the device is up (app_back_button). After a wipe it calls
// app_reset_done so the screen says what happened.
void app_back_button(app_t* app, rb_action_t a, uint32_t now, fx_list_t* fx);
void app_back_button_sample(app_t* app, bool pressed, uint32_t now, fx_list_t* fx);
void app_reset_done(app_t* app, uint32_t now);
bool app_reset_confirming(const app_t* app, uint32_t now);  // RESET EVERYTHING? is on screen
int app_session_count(const app_t* app);
int app_pending_count(const app_t* app);
const char* app_status_name(sess_status_t s);
// StopFailure error type → what the screen says ("rate_limit" → "RATE LIMIT"; unknown → "API ERROR").
const char* app_api_error_label(const char* error);
// The session's last turn ended on an API error less than APP_ERROR_SHOW_MS ago (and nothing started since).
bool app_session_error_showing(const session_t* s, uint32_t now);
