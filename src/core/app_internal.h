// Between the core's own modules only (shells and tests use core/app.h, core/router.h, core/core.h).
//
// Module map (each owns the app_t fields listed in app.h next to it):
//   app.c               entry points: init, press dispatch, tick, render dispatch, lightbar, hint
//   claude/sessions.c   the Claude app's sessions: hooks in → session state; home + STOP screens' buttons
//   claude/prompts.c    parked requests (permission / question / what next): park, answer, time out
//   menu.c              the PS menu (rows = sessions, then apps from the registry)
//   apps/registry.c     the list of menu apps (apps/apps.h); one file per app in apps/
//   overlays.c          drawn over everything: power-on pairing window, CONNECT <computer>?, hints
//   pairing.c           computers asking to connect + their tokens (service, no screen of its own)
#pragma once
#include "core/app.h"
#include "core/ui/fb.h"
#include "core/ui/text.h"

// ---- app.c
static inline bool app_time_reached(uint32_t now, uint32_t deadline) { return (int32_t)(now - deadline) >= 0; }
uint32_t app_status_color(sess_status_t s);
void app_update_lightbar(app_t* app, fx_list_t* fx);
void app_set_hint(app_t* app, const char* text, uint32_t now);
// The view changed away from `was` (however that happened): runs the leave hook of the app that owned it
// (e.g. PAIR CONTROLLER turns the controller search off). No-op if the view didn't change.
void app_view_left(app_t* app, view_t was, fx_list_t* fx);

// ---- apps/settings_app.c (owns app->set, app->setui and the idle fields)
void app_settings_restore_defaults(app_t* app, fx_list_t* fx);  // SETTINGS → DEFAULTS (colour order kept)
void app_settings_changed(app_t* app, const char* what, fx_list_t* fx);  // sanitize, log, FX_SETTINGS
void app_settings_preview(app_t* app, uint32_t now);  // the web page is adjusting colours: test pattern for a while
bool app_settings_render_preview(const app_t* app, fb_t* fb, uint32_t now);  // true: drew the test pattern
bool app_idle_press(app_t* app, uint32_t now);  // true: the press only woke the screen (swallow it)
void app_idle_tick(app_t* app, uint32_t now, fx_list_t* fx);

// ---- claude/sessions.c
session_t* sessions_focused(app_t* app);  // NULL if none
int sessions_get_or_create(app_t* app, const char* host, const char* id, uint32_t now);  // -1: table full
void sessions_remove(app_t* app, int si, fx_list_t* fx);  // answers its prompts {} first
void sessions_cycle(app_t* app, int dir);
bool sessions_working(const session_t* s);  // thinking or running a tool
void claude_press_home(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx);
void claude_press_stop(app_t* app, button_t b, uint32_t now, fx_list_t* fx);

// ---- claude/prompts.c
int prompts_for_session(const app_t* app, int si);       // how many are waiting
int prompts_oldest(const app_t* app, int session_or_minus1);  // index, or -1
void prompts_open(app_t* app, int pi);                    // show it (VIEW_PROMPT)
void prompts_park(app_t* app, const hook_t* h, int si, uint32_t req_id, pend_kind_t kind, uint32_t now, fx_list_t* fx);
// Reply (body NULL → the connection is gone, no reply) and free the slot.
void prompts_resolve(app_t* app, int pi, char* body, const char* why, fx_list_t* fx);
void prompts_press(app_t* app, button_t b, uint32_t held, fx_list_t* fx);
void prompts_tick(app_t* app, uint32_t now, fx_list_t* fx);  // deadlines → {} (the terminal asks)
// DONE · NEXT? polls (POST /hooks/next). Park replaces the session's older poll; over APP_MAX_POLLS the oldest goes.
void prompts_poll_park(app_t* app, int si, uint32_t req_id, uint32_t now, fx_list_t* fx);
int prompts_poll_for_session(const app_t* app, int si);  // index, or -1
void prompts_poll_open(app_t* app, int i);                // VIEW_NEXT
void prompts_poll_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx);
// Answer it with nothing (Claude stays done); session -1 = every poll. host: polls of that machine's sessions.
void prompts_poll_release_session(app_t* app, int si, const char* why, fx_list_t* fx);
// Answer the session's held NEXT? poll with `text` (Claude wakes with it). false = none held.
bool prompts_poll_reply_session(app_t* app, int si, const char* text, const char* why, fx_list_t* fx);
void prompts_poll_release_host(app_t* app, const char* host, const char* why, fx_list_t* fx);

// ---- menu.c
void menu_open(app_t* app);
void menu_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx);
void menu_render(const app_t* app, fb_t* fb, uint32_t now);
const char* menu_row_id(const menu_item_t* it);  // "session", "snake"... (/api/v1/state "menu_row")
void menu_forget_session(app_t* app, int si);  // a session slot ended or is reused: drop menu levels on it
// Open the menu straight on the NETWORK level (from HOME), selection on `want` (NULL: first row). For the NETWORK
// row, and ○ from the NETWORK info screen.
void menu_open_network(app_t* app, menu_kind_t want);
void wifi_pick_open(app_t* app, uint32_t now, fx_list_t* fx);  // NETWORK → CHOOSE WIFI (apps/wifi_pick.c)
void menu_push_forget(app_t* app);  // FORGET WIFI? confirm level, on top of NETWORK
void name_keys_open(app_t* app, int si, uint32_t now);  // NAME → TYPE A NAME (apps/name_pick.c)
void computer_rename_open(app_t* app, int slot, uint32_t now);  // apps/name_pick.c: COMPUTERS → □ RENAME
void name_list_open(app_t* app, int si, uint32_t now);  // NAME → PICK A NAME
void menu_pop(app_t* app);          // up one level

// ---- apps/network.c (the NETWORK level's rows; menu.c draws and navigates them)
int network_menu_items(const app_t* app, menu_item_t* out, int max);  // NETWORK / FORGET level rows
void network_row_look(const app_t* app, const menu_item_t* it, char* label, size_t n, glyph_t* g, rgb_t* c);
void network_choose(app_t* app, const menu_item_t* it, uint32_t now, fx_list_t* fx);

// ---- overlays.c
bool overlay_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx);  // true: an overlay took the press
void overlay_tick(app_t* app, uint32_t now);
bool overlay_render(const app_t* app, fb_t* fb, uint32_t now);  // true: it covers the whole screen
void overlay_render_hint(const app_t* app, fb_t* fb, uint32_t now);
// back button screens (reset_screen.c): above every other overlay
void reset_tick(app_t* app, uint32_t now);
bool reset_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx);
bool reset_render(const app_t* app, fb_t* fb, uint32_t now);
void boot_render(const app_t* app, fb_t* fb, uint32_t now);

// ---- ui/view_claude.c (the Claude app's screens)
void view_claude_home(const app_t* app, fb_t* fb, uint32_t now);
// READ: a teleprompter of the focused session's latest exchange, your prompt then Claude's words (△ on its screen).
void view_claude_read(const app_t* app, fb_t* fb, uint32_t now);
// Claude's part of READ for a session (cleaned): its words (SAID_CLAUDE), else what it's doing (SAID_NONE).
const char* claude_read_text(const session_t* s, said_by_t* by);
// One row of the READ script: len chars of text; part = 0 you, 1 the rule between, 2 Claude, 3 status, 4 empty.
typedef struct {
  const char* text;
  uint8_t len;
  uint8_t part;
} read_row_t;
// Build the script: your prompt's rows, a rule, Claude's rows (either may be missing). *part_y (may be NULL) =
// where Claude's first row starts (px into the script; 0 when there's no prompt before it). Returns the row count.
int claude_read_script(const session_t* s, read_row_t* rows, int max, int* part_y);
// Upward scroll (px) of a script content_h px tall, t ms after it (re)started, at speed 0..2 (5 / 8 / 20 px/s):
// hold 2 s, 1 px steps, hold 2 s again with Claude's first row (part_y) on top, on to the end, hold 3 s, again.
// from_part: start on Claude's part (its words changed last). *fade_pct (may be NULL): the lap's fade out / in.
int claude_read_scroll(int content_h, int part_y, bool from_part, uint32_t t, int speed, int* fade_pct);
// The READ header's word: the turn's spinner word / NEEDS YOU / DONE / READY (never a name or folder).
const char* claude_read_title(const session_t* s, char* buf, size_t n);
void view_claude_prompt(const app_t* app, const pending_t* p, fb_t* fb, uint32_t now);
void view_claude_stop(const app_t* app, fb_t* fb, uint32_t now);
void view_claude_next(const app_t* app, const poll_t* p, fb_t* fb, uint32_t now);
bool view_session_needs_you(const app_t* app, int si);
