#include <ctype.h>
// Claude views: home (session carousel), permission prompt, question picker. Implements app_render().
#include <stdio.h>
#include <string.h>

#include "core/app.h"
#include "core/ui/btn.h"
#include "core/ui/text.h"
#include "core/ui/view_diag_pad.h"

#define C_WHITE rgb(230, 230, 238)
#define C_DIM rgb(110, 110, 125)
#define C_FAINT rgb(45, 45, 55)
#define C_ORANGE rgb(255, 138, 61)
#define C_AMBER rgb(255, 176, 61)
#define C_BLUE rgb(90, 170, 255)
#define C_GREEN rgb(61, 220, 132)
#define C_PINK rgb(255, 111, 216)
#define C_MAGENTA rgb(255, 61, 200)
#define C_YELLOW rgb(255, 210, 61)
#define C_RED rgb(255, 90, 106)

// Buttons on screen follow the connected controller (shapes on a DualSense, letters on a Switch pad) and its
// face layout setting. Views name ROLES (BTN_CROSS = confirm, BTN_CIRCLE = back); core/padmap.h does the rest.
static void role_btn(const app_t* app, fb_t* fb, int x, int y, button_t role, rgb_t c) {
  pad_kind_t k = app_pad_kind(app);
  btn_draw(fb, x, y, k, app_face_layout(app, k), role, c);
}

static const char* role_name(const app_t* app, button_t role) {
  pad_kind_t k = app_pad_kind(app);
  return padmap_button_name(k, app_face_layout(app, k), role);
}

static int ordinal(const app_t* app, int si, int* total) {
  int k = 0, pos = 0;
  for (int i = 0; i < APP_MAX_SESSIONS; i++)
    if (app->sessions[i].used) {
      if (i == si) pos = k;
      k++;
    }
  *total = k;
  return pos;
}

// The Claude app with nothing connected yet (after a reboot, or no Claude Code pointed at us).
//   ✸ CLAUDE                 header, like every app
//   WAITING FOR CLAUDE CODE  (scrolls)
//   USB / 192.168.1.42 / WIFI JOINING...   how Claude Code reaches this Tidbyt
//   PS = MENU                the way out to the other apps
static void view_empty(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(60, 25, 10));
  glyph_draw(fb, 1, 1, GLYPH_SPARK, (now / 600) % 2 ? C_ORANGE : rgb(150, 70, 25));
  text_draw(fb, 8, 1, "CLAUDE", C_ORANGE);
  text_ticker(fb, 0, 9, 64, "WAITING FOR CLAUDE CODE", C_WHITE, now);
  char where[80];
  rgb_t wc = C_BLUE;
  if (app->net_ip[0]) snprintf(where, sizeof(where), "%s  %s", app->net_ip, app->net_host);  // IP first: fits unscrolled
  else if (!strcmp(app->net_state, "joining")) snprintf(where, sizeof(where), "USB - WIFI JOINING...");
  else if (!strcmp(app->net_state, "setup")) {
    snprintf(where, sizeof(where), "USB - WIFI SETUP ON");
    wc = C_YELLOW;
  } else snprintf(where, sizeof(where), "USB");
  text_ticker(fb, 0, 17, 64, where, wc, now);
  char menu[24];
  snprintf(menu, sizeof(menu), "%s = MENU", role_name(app, BTN_PS));
  text_draw(fb, 0, 25, menu, C_FAINT);
}

// Home menu NETWORK row: "192.168.1.42" (green ⏺, fits 64px) / "WIFI JOINING" / "WIFI OFF".
static void network_label(const app_t* app, char* out, size_t n, rgb_t* c) {
  if (!strcmp(app->net_state, "setup")) {
    snprintf(out, n, "WIFI SETUP ON");
    *c = C_YELLOW;
  } else if (app->net_ip[0]) {
    snprintf(out, n, "%s", app->net_ip);
    *c = C_GREEN;
  } else if (!strcmp(app->net_state, "joining")) {
    snprintf(out, n, "WIFI JOINING");
    *c = C_AMBER;
  } else {
    snprintf(out, n, "WIFI OFF");
    *c = C_DIM;
  }
}

// Claude Code's permission mode, as its terminal footer shows it ("⏵⏵ auto mode on", "⏸ plan mode on").
static const char* mode_badge(const char* m, rgb_t* c) {
  if (!m[0] || !strcmp(m, "default")) return NULL;
  if (!strcmp(m, "auto")) { *c = C_AMBER; return "AUTO"; }
  if (!strcmp(m, "acceptEdits")) { *c = rgb(175, 135, 255); return "EDITS"; }
  if (!strcmp(m, "plan")) { *c = rgb(72, 200, 200); return "PLAN"; }
  if (!strcmp(m, "bypassPermissions")) { *c = C_RED; return "BYPASS"; }
  *c = C_DIM;
  return m;  // unknown future mode: show it raw (the font upper-cases)
}

// "22S" / "1M41S" / "2H5M" — the terminal spinner's "(1m 41s)".
static void fmt_elapsed(uint32_t ms, char* out, size_t n) {
  uint32_t s = ms / 1000;
  if (s < 60) snprintf(out, n, "%uS", (unsigned)s);
  else if (s < 3600) snprintf(out, n, "%uM%uS", (unsigned)(s / 60), (unsigned)(s % 60));
  else snprintf(out, n, "%uH%uM", (unsigned)(s / 3600), (unsigned)(s / 60 % 60));
}

// Our own spinner words (Claude Code picks a random one per turn too); stable for the whole turn.
static const char* spinner_word(uint32_t turn_ms) {
  static const char* W[] = {"THINKING", "PONDERING", "TINKERING", "BREWING", "NOODLING",
                            "CRAFTING", "SCHEMING", "MUSING", "WHIRRING", "CONJURING"};
  return W[(turn_ms / 7) % (sizeof(W) / sizeof(W[0]))];
}

#define C_CYAN rgb(80, 200, 220)
#define C_RULE rgb(60, 60, 72)

// Home: one session, laid out like the Claude Code terminal.
//   ✽ TINKERING   1M41S        spinner (orange) · or ✓ DONE (green) · ❯ READY (idle)
//   ⏺ BASH PIO TEST -E…        current tool + what it's doing · or the prompt / last message
//   HDK @ MACBOOK        2!    project @ machine · waiting prompts
//   ───────────────────────
//   ⏵⏵ AUTO · 1 SHELL          mode (amber) · background shells (cyan), like the terminal footer
static void view_home(const app_t* app, fb_t* fb, uint32_t now) {
  int si = app->focus_session;
  if (si < 0 || !app->sessions[si].used) {
    view_empty(app, fb, now);
    return;
  }
  const session_t* s = &app->sessions[si];
  int total, pos = ordinal(app, si, &total);
  char buf[64];
  bool working = s->status == SESS_THINKING || s->status == SESS_TOOL || s->status == SESS_NEEDS_YOU;

  // row 0: spinner / state
  if (app_session_quiet(s, now)) {  // working, but nothing heard for minutes: don't fake a live spinner
    glyph_draw(fb, 0, 0, GLYPH_SPARK, C_FAINT);
    char ago[24];
    fmt_elapsed(now - s->updated_ms, ago, sizeof(ago));
    int aw = text_width(ago);
    text_draw(fb, 64 - aw, 0, ago, C_DIM);
    text_draw_clip(fb, 7, 0, "NO NEWS", C_DIM, 7, 62 - aw);
  } else if (working) {
    rgb_t sc = s->status == SESS_NEEDS_YOU ? C_MAGENTA : C_ORANGE;
    glyph_draw(fb, 0, 0, s->status == SESS_NEEDS_YOU ? GLYPH_BANG : GLYPH_SPARK, (now / 300) % 2 ? rgb_dim(sc, 55) : sc);
    char el[16];
    fmt_elapsed((int32_t)(now - s->turn_ms) > 0 ? now - s->turn_ms : 0, el, sizeof(el));  // wrap-safe
    int ew = text_width(el);
    text_draw(fb, 64 - ew, 0, el, C_DIM);
    if (s->stop_requested) text_draw(fb, 7, 0, "STOPPING", (now / 250) % 2 ? C_RED : rgb_dim(C_RED, 50));
    else text_ticker(fb, 7, 0, 57 - ew - 2,
                     s->status == SESS_NEEDS_YOU ? "NEEDS YOU" : s->focus[0] ? s->focus : spinner_word(s->turn_ms), sc, now);
  } else if (s->stop_outcome == STOP_DONE) {
    fb_rect(fb, 1, 1, 3, 3, C_RED);  // ■
    text_draw(fb, 7, 0, "STOPPED", C_RED);
  } else if (s->status == SESS_DONE) {
    glyph_draw(fb, 0, 0, GLYPH_CHECK, C_GREEN);
    text_ticker(fb, 7, 0, 57, s->stop_outcome == STOP_TOO_LATE ? "FINISHED FIRST" : s->focus[0] ? s->focus : "DONE", C_GREEN, now);
  } else {
    glyph_draw(fb, 0, 0, GLYPH_CHEVRON, C_DIM);
    if (s->focus[0]) text_ticker(fb, 7, 0, 57, s->focus, C_WHITE, now);
    else text_draw(fb, 7, 0, "READY", C_DIM);
  }

  // row 1: ⏺ TOOL detail  (or the prompt / Claude's last message)
  if (s->status == SESS_TOOL || (s->status == SESS_NEEDS_YOU && s->tool[0])) {
    glyph_draw(fb, 0, 7, GLYPH_DOT, C_GREEN);
    int tw = text_width(s->tool);  // tool name stays put, like "⏺ Bash(…)"; only the details scroll
    if (tw > 30) tw = 30;
    text_draw_clip(fb, 6, 7, s->tool, C_WHITE, 6, 6 + tw);
    text_ticker(fb, 6 + tw + 3, 7, 58 - tw - 3, s->detail, C_DIM, now);
  } else {
    glyph_draw(fb, 0, 7, s->status == SESS_DONE ? GLYPH_DOT : GLYPH_CHEVRON, s->status == SESS_DONE ? C_WHITE : C_DIM);
    text_ticker(fb, 6, 7, 58, s->detail, s->status == SESS_DONE ? C_WHITE : C_DIM, now);
  }

  // row 2: project @ machine (+ subagents) · waiting prompts
  int right = 64;
  int waiting = app_pending_count(app);
  if (waiting) {
    snprintf(buf, sizeof(buf), "%d!", waiting);
    right -= text_width(buf);
    text_draw(fb, right, 14, buf, (now / 500) % 2 ? C_MAGENTA : rgb(120, 20, 90));
    right -= 3;
  }
  if (s->subagents) snprintf(buf, sizeof(buf), "%s @ %s +%dAG", s->project[0] ? s->project : "?", s->host, s->subagents);
  else snprintf(buf, sizeof(buf), "%s @ %s", s->project[0] ? s->project : "?", s->host);
  text_ticker(fb, 0, 14, right, buf, C_FAINT, now);

  // rule + footer: ⏵⏵ AUTO · 1 SHELL
  fb_rect(fb, 0, 21, 64, 1, C_RULE);
  int x = 0;
  rgb_t mc;
  const char* badge = mode_badge(s->mode, &mc);
  if (badge) {
    glyph_draw(fb, x, 24, strcmp(s->mode, "plan") ? GLYPH_FF : GLYPH_PAUSE, mc);
    text_draw(fb, x + 6, 24, badge, mc);
    x += 6 + text_width(badge);
  }
  if (s->bg_tasks > 0) {
    if (x) {
      fb_px(fb, x + 2, 26, C_DIM);  // the terminal's " · " separator
      x += 5;
    }
    snprintf(buf, sizeof(buf), "%d SHELL%s", s->bg_tasks, s->bg_tasks == 1 ? "" : "S");
    text_draw(fb, x, 24, buf, C_CYAN);
  }

  // □ lit = "wait for me when done" is on for this session
  if (s->wait_for_me) role_btn(app, fb, 59, 24, BTN_SQUARE, C_PINK);

  // "esc to interrupt" → "✕ STOP" while working, when there's room (like the terminal footer). ✕ opens
  // STOP CLAUDE?; ○ is "back" (it said ○ STOP until the grammar changed). Not while it needs you: ✕ opens the prompt.
  if ((s->status == SESS_THINKING || s->status == SESS_TOOL) && !s->stop_requested && !app_session_quiet(s, now)) {
    int hx = 64 - 21 - (s->wait_for_me ? 7 : 0);
    bool room = true;
    if (badge) room = 6 + text_width(badge) + (s->bg_tasks > 0 ? 5 + 8 * 4 : 0) < hx - 2;
    else if (s->bg_tasks > 0) room = 8 * 4 < hx - 2;
    if (room) {
      (void)hx;  // no STOP hint here: stopping lives in the PS menu (STOP <PROJECT>), never one button away
    }
  }

  // bottom: which session you're on — only when there is more than one
  if (total > 1)
    for (int i = 0; i < total && i < 12; i++) fb_rect(fb, i * 5, 31, 3, 1, i == pos ? C_ORANGE : C_FAINT);
}

// Header bar; "+N" on the right when N other prompts are waiting.
static void prompt_header(fb_t* fb, const char* title, rgb_t fg, rgb_t bg, int others, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, bg);
  char more[16] = "";  // sized for any int so GCC -Wformat-truncation stays quiet on the device build
  if (others > 0) snprintf(more, sizeof(more), "+%d", others > 99 ? 99 : others);
  int mw = text_width(more);
  text_ticker(fb, 1, 1, 62 - (mw ? mw + 2 : 0), title, fg, now);
  if (mw) text_draw(fb, 63 - mw, 1, more, C_MAGENTA);
}

static void view_permission(const app_t* app, const pending_t* p, fb_t* fb, uint32_t now) {
  const session_t* s = &app->sessions[p->session];
  char title[96];
  if (p->summary[0]) {  // two lines of text: Claude's description, then the real command; the machine joins the header
    snprintf(title, sizeof(title), "ALLOW %s? %s @ %s", p->tool[0] ? p->tool : "TOOL", s->project[0] ? s->project : "?", s->host);
    prompt_header(fb, title, C_PINK, (now / 600) % 2 ? rgb(58, 15, 51) : rgb(42, 10, 37), app_pending_count(app) - 1, now);
    text_ticker(fb, 0, 9, 64, p->summary, C_WHITE, now);
    text_ticker(fb, 0, 16, 64, p->detail, C_DIM, now);  // what will actually run: always visible
  } else {
    snprintf(title, sizeof(title), "ALLOW %s?", p->tool[0] ? p->tool : "TOOL");
    prompt_header(fb, title, C_PINK, (now / 600) % 2 ? rgb(58, 15, 51) : rgb(42, 10, 37), app_pending_count(app) - 1, now);
    text_ticker(fb, 0, 9, 64, p->detail[0] ? p->detail : "(no details)", C_WHITE, now);
    char who[48];
    snprintf(who, sizeof(who), "%s @ %s", s->project[0] ? s->project : "?", s->host);
    text_ticker(fb, 0, 16, 64, who, C_DIM, now);
  }
  // buttons spread across the bottom; the focused one is bright and underlined (✕ presses it)
  int n = app_permission_buttons(p);
  int focus = (app->held & BTN_R2) && p->suggestions_json ? 1 : p->cursor;  // holding R2 previews ALWAYS
  const char* label[3];
  int w[3], total = 0;
  bool edits = app_always_is_accept_edits(p);  // ALWAYS = switch this session to accept-edits mode
  for (int i = 0; i < n; i++) {
    perm_button_t pb = app_permission_button(p, i);
    label[i] = pb == PB_YES ? "YES" : pb == PB_ALWAYS ? (edits ? "EDITS" : "ALWAYS") : "NO";
    w[i] = text_width(label[i]);
    total += w[i];
  }
  int gap = (64 - total) / (n + 1), x = gap;
  for (int i = 0; i < n; i++) {
    perm_button_t pb = app_permission_button(p, i);
    rgb_t c = pb == PB_NO ? C_GREEN : pb == PB_ALWAYS && edits ? rgb(175, 135, 255) : C_BLUE;  // EDITS = footer's mode colour
    bool on = i == focus;
    text_draw(fb, x, 24, label[i], on ? c : rgb_dim(c, 35));
    if (on) fb_rect(fb, x - 1, 30, w[i] + 2, 1, C_WHITE);
    x += w[i] + gap;
  }
}

static void view_question(const app_t* app, const pending_t* p, fb_t* fb, uint32_t now) {
  const hook_question_t* q = &p->questions[p->q_index];
  char title[40];
  if (p->n_questions > 1) snprintf(title, sizeof(title), "%s %d/%d", q->header[0] ? q->header : "Q", p->q_index + 1, p->n_questions);
  else snprintf(title, sizeof(title), "%s", q->header[0] ? q->header : "QUESTION");
  prompt_header(fb, title, C_YELLOW, rgb(40, 34, 8), app_pending_count(app) - 1, now);
  text_ticker(fb, 0, 8, 64, q->text, C_DIM, now);
  // two visible option rows, scrolled so the cursor is visible
  int first = p->cursor > 0 ? p->cursor - 1 : 0;
  if (first + 2 > q->n_options) first = q->n_options > 2 ? q->n_options - 2 : 0;
  for (int r = 0; r < 2 && first + r < q->n_options; r++) {
    int o = first + r, y = 14 + r * 6;
    bool cur = o == p->cursor, chosen = p->chosen[p->q_index] & (1u << o);
    if (cur) fb_rect(fb, 0, y - 1, 64, 7, rgb(27, 42, 68));
    int x = 0;
    if (q->multi) {
      fb_rect(fb, 1, y + 1, 3, 3, chosen ? C_GREEN : C_FAINT);
      x = 6;
    } else {
      text_draw(fb, 0, y, cur ? ">" : " ", C_WHITE);
      x = 5;
    }
    if (cur) text_ticker(fb, x, y, 64 - x, q->options[o], C_WHITE, now);
    else text_draw_clip(fb, x, y, q->options[o], C_DIM, x, 64);
  }
  role_btn(app, fb, 0, 27, BTN_CROSS, C_BLUE);
  text_draw(fb, 7, 27, q->multi ? "PICK" : "OK", C_BLUE);
  if (q->multi) {
    role_btn(app, fb, 26, 27, BTN_SQUARE, C_PINK);
    text_draw(fb, 33, 27, "SEND", C_PINK);
  }
  role_btn(app, fb, 59, 27, BTN_TRIANGLE, C_FAINT);
}

static bool session_needs_you(const app_t* app, int si) {
  for (int i = 0; i < APP_MAX_PENDING; i++)
    if (app->pending[i].used && app->pending[i].session == si) return true;
  return false;
}

// WiFi setup (§4c): join the Tidbyt's own network with the password shown, then open the address.
//   WIFI SETUP              header
//   JOIN CLAUDE-TIDBYT-2374 (scrolls)
//   PASS K7QF3M9P
//   192.168.4.1             → or the join progress
static void view_setup(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(20, 50, 110));
  text_draw(fb, 1, 1, "WIFI SETUP", C_WHITE);
  if (strcmp(app->net_state, "setup") || !app->setup_ssid[0]) {  // asked for, not up yet
    text_ticker(fb, 0, 12, 64, "STARTING...", C_DIM, now);
    return;
  }
  char line[96];  // fits the longest message with a 32-char SSID
  snprintf(line, sizeof(line), "JOIN %s", app->setup_ssid);
  text_ticker(fb, 0, 9, 64, line, C_WHITE, now);
  text_draw(fb, 0, 17, "PASS", C_DIM);
  if (strlen(app->setup_pass) == 8) {  // "4827 1936": two groups are easier to read across a room and type
    char grp[10];
    snprintf(grp, sizeof(grp), "%.4s %.4s", app->setup_pass, app->setup_pass + 4);
    text_draw(fb, 19, 17, grp, C_YELLOW);
  } else {
    text_draw(fb, 19, 17, app->setup_pass, C_YELLOW);
  }
  if (!strcmp(app->join_state, "joining")) {
    snprintf(line, sizeof(line), "JOINING %s...", app->join_ssid);
    text_ticker(fb, 0, 25, 64, line, (now / 400) % 2 ? C_AMBER : rgb_dim(C_AMBER, 50), now);
  } else if (!strcmp(app->join_state, "failed")) {
    snprintf(line, sizeof(line), "COULDN'T JOIN %s - WRONG PASSWORD?", app->join_ssid);
    text_ticker(fb, 0, 25, 64, line, C_RED, now);
  } else if (!strcmp(app->join_state, "ok")) {
    snprintf(line, sizeof(line), "JOINED %s %s", app->join_ssid, app->net_ip);
    text_ticker(fb, 0, 25, 64, line, C_GREEN, now);
  } else {
    // the controller is paused while setup runs (one radio): alternate the address with how to get it back
    if ((now / 3000) % 3 == 2) {
      snprintf(line, sizeof(line), "CONTROLLER PAUSED - %s AFTER", role_name(app, BTN_PS));
      text_ticker(fb, 0, 25, 64, line, C_DIM, now);
    }
    else text_draw(fb, 0, 25, app->setup_ip[0] ? app->setup_ip : "192.168.4.1", C_CYAN);
  }
}

// Power-on: 10 s to pair a controller (no button on the Tidbyt: restarting it is "pair").
static void view_boot(const app_t* app, fb_t* fb, uint32_t now) {
  int left = (int)((int32_t)(app->boot_until - now) + 999) / 1000;
  if (left < 0) left = 0;
  if (left > (int)(app->boot_window_ms / 1000)) left = (int)(app->boot_window_ms / 1000);
  fb_rect(fb, 0, 0, 64, 7, rgb(60, 20, 55));
  glyph_draw(fb, 1, 1, GLYPH_PAD, C_PINK);
  text_draw(fb, 9, 1, "PAIR?", C_WHITE);
  char n[8];
  snprintf(n, sizeof(n), "%d", left);
  text_draw(fb, 63 - text_width(n), 1, n, C_YELLOW);
  text_ticker(fb, 0, 9, 64, "DUALSENSE: HOLD PS + CREATE   SWITCH PRO / JOY-CON: HOLD SYNC", C_WHITE, now);
  char press[24];
  snprintf(press, sizeof(press), "OR PRESS %s", role_name(app, BTN_PS));
  text_draw(fb, 0, 17, press, C_DIM);
  // shrinking bar = time left
  int w = (int)((int64_t)(int32_t)(app->boot_until - now) * 64 / (app->boot_window_ms ? app->boot_window_ms : 1));
  if (w < 0) w = 0;
  if (w > 64) w = 64;
  fb_rect(fb, 0, 26, 64, 3, rgb(30, 15, 30));
  fb_rect(fb, 0, 26, w, 3, C_PINK);
}

// NETWORK: how this Tidbyt is reachable. Changing WiFi happens from the Mac: tb.py wifi (over USB).
static void view_net(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(15, 45, 70));
  glyph_draw(fb, 1, 1, GLYPH_DOT, C_BLUE);
  text_draw(fb, 8, 1, "NETWORK", C_WHITE);
  char line[96];
  if (app->net_ip[0]) {
    snprintf(line, sizeof(line), "WIFI %s", app->wifi_ssid[0] ? app->wifi_ssid : "");
    text_ticker(fb, 0, 9, 64, line, C_GREEN, now);
    text_ticker(fb, 0, 17, 64, app->net_ip, C_CYAN, now);
  } else {
    snprintf(line, sizeof(line), "WIFI %s", !strcmp(app->net_state, "joining") ? "JOINING..." : "OFF - USB ONLY");
    text_ticker(fb, 0, 9, 64, line, C_DIM, now);
    text_ticker(fb, 0, 17, 64, "SET IT FROM THE MAC: TB.PY WIFI", C_FAINT, now);
  }
  role_btn(app, fb, 0, 25, BTN_CIRCLE, C_RED);
  text_draw(fb, 7, 25, "BACK", C_FAINT);
}

// PAIR CONTROLLER: searching only while this app is open (the radio is shared with WiFi).
static void view_pair(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(60, 20, 55));
  glyph_draw(fb, 1, 1, GLYPH_PAD, C_PINK);
  text_draw(fb, 9, 1, "PAIRING", C_WHITE);
  if ((now / 500) % 2) fb_rect(fb, 46, 2, 2, 2, C_PINK);  // searching blink
  // Switch Pro: the small button on top by the USB port · Joy-Con: the one on the rail (lights start running)
  text_ticker(fb, 0, 9, 64, "DUALSENSE: HOLD PS + CREATE   SWITCH PRO / JOY-CON: HOLD SYNC BUTTON", C_WHITE, now);
  if (app->forget_armed) {
    fb_rect(fb, 0, 15, 64, 9, rgb(70, 10, 20));
    char again[48];
    snprintf(again, sizeof(again), "FORGET ALL CONTROLLERS? %s AGAIN", role_name(app, BTN_TRIANGLE));
    text_ticker(fb, 0, 17, 64, again, C_WHITE, now);
  } else if (app->forgot_at && now - app->forgot_at < 4000) {
    text_ticker(fb, 0, 17, 64, "ALL CONTROLLERS FORGOTTEN", C_YELLOW, now);
  } else if (app->pad_name[0]) {
    char line[48];
    snprintf(line, sizeof(line), "ON: %s", app->pad_name);
    text_ticker(fb, 0, 17, 64, line, C_GREEN, now);
  } else {
    text_draw(fb, 0, 17, "SEARCHING...", C_DIM);
  }
  role_btn(app, fb, 0, 25, BTN_CIRCLE, C_RED);
  text_draw(fb, 7, 25, "DONE", C_FAINT);
  role_btn(app, fb, 30, 25, BTN_TRIANGLE, C_GREEN);
  text_draw(fb, 37, 25, "FORGET", C_FAINT);
}

// CONNECT <COMPUTER>?  A computer asked to use this Tidbyt; the code matches the one it shows. ✕ yes · ○ no.
static void view_connect(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(20, 50, 90));
  text_draw(fb, 1, 1, "CONNECT?", C_WHITE);
  int left = (int)((int32_t)(app->pair.deadline - now) + 999) / 1000;
  if (left < 0) left = 0;
  if (left > (int)(APP_PAIR_TTL_MS / 1000)) left = (int)(APP_PAIR_TTL_MS / 1000);
  char n[8];
  snprintf(n, sizeof(n), "%d", left);
  text_draw(fb, 63 - text_width(n), 1, n, C_DIM);
  char name[32];
  snprintf(name, sizeof(name), "%s", app->pair.name);
  for (char* c = name; *c; c++) *c = (char)toupper((unsigned char)*c);
  text_ticker(fb, 0, 9, 64, name, C_WHITE, now);
  text_draw(fb, 0, 17, "CODE", C_DIM);
  text_draw(fb, 22, 17, app->pair.code, C_YELLOW);
  glyph_draw(fb, 2, 25, GLYPH_CROSS, C_BLUE);
  text_draw(fb, 8, 25, "YES", C_GREEN);
  glyph_draw(fb, 34, 25, GLYPH_CIRCLE, C_RED);
  text_draw(fb, 40, 25, "NO", C_DIM);
}

// COMPUTERS: the computers you approved. ↑/↓ select · △△ remove · ○ back.
static void view_computers(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(20, 50, 90));
  text_draw(fb, 1, 1, "COMPUTERS", C_WHITE);
  int idx[APP_MAX_CLIENTS], n = 0;
  for (int i = 0; i < APP_MAX_CLIENTS; i++)
    if (app->clients[i].used) idx[n++] = i;
  if (!n) {
    text_ticker(fb, 0, 10, 64, "NONE YET - CONNECT FROM A COMPUTER", C_DIM, now);
  } else {
    int cur = app->computers_cursor < n ? app->computers_cursor : n - 1;
    int first = cur > 1 ? cur - 1 : 0;
    if (first + 2 > n) first = n > 2 ? n - 2 : 0;
    for (int r = 0; r < 2 && first + r < n; r++) {
      int y = 9 + r * 7;
      bool sel = first + r == cur;
      if (sel) fb_rect(fb, 0, y - 1, 64, 7, rgb(28, 36, 60));
      char name[32];
      snprintf(name, sizeof(name), "%s", app->clients[idx[first + r]].name);
      for (char* c = name; *c; c++) *c = (char)toupper((unsigned char)*c);
      if (sel) text_ticker(fb, 1, y, 63, name, C_WHITE, now);
      else text_draw(fb, 1, y, name, C_DIM);
    }
  }
  if (app->computers_armed) {
    fb_rect(fb, 0, 23, 64, 9, rgb(70, 10, 20));
    text_ticker(fb, 0, 25, 64, "REMOVE IT? TRIANGLE AGAIN", C_WHITE, now);
    return;
  }
  glyph_draw(fb, 0, 25, GLYPH_CIRCLE, C_RED);
  text_draw(fb, 7, 25, "BACK", C_FAINT);
  if (n) {
    glyph_draw(fb, 30, 25, GLYPH_TRIANGLE, C_GREEN);
    text_draw(fb, 37, 25, "REMOVE", C_FAINT);
  }
}

// STOP CLAUDE?  ✕ stop (at Claude's next step) · ○ back. Reached only by ✕ on a working session.
static void view_stop(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(90, 15, 25));
  text_draw(fb, 1, 1, "STOP CLAUDE?", C_WHITE);
  int si = app->focus_session;
  if (si >= 0 && app->sessions[si].used) {
    const session_t* s = &app->sessions[si];
    char who[64];
    snprintf(who, sizeof(who), "%s @ %s", s->project[0] ? s->project : "?", s->host);
    text_ticker(fb, 0, 9, 64, s->focus[0] ? s->focus : who, C_WHITE, now);
    text_ticker(fb, 0, 16, 64, s->detail, C_DIM, now);
  }
  role_btn(app, fb, 2, 25, BTN_CROSS, C_BLUE);
  text_draw(fb, 8, 25, "STOP", C_RED);
  role_btn(app, fb, 34, 25, BTN_CIRCLE, C_RED);
  text_draw(fb, 40, 25, "BACK", C_DIM);
}

// PS menu: your Claude sessions, then apps. ↑/↓ select, ✕ open, ○ back.
static void view_menu(const app_t* app, fb_t* fb, uint32_t now) {
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(app, items, APP_MENU_MAX);
  int cur = app_menu_resolve(app, items, n);  // follows the selected item if rows moved
  glyph_draw(fb, 0, 0, GLYPH_SPARK, C_ORANGE);
  text_draw(fb, 7, 0, "HOME", C_WHITE);
  int waiting = app_pending_count(app);
  if (waiting) {
    char w[8];
    snprintf(w, sizeof(w), "%d!", waiting);
    text_draw(fb, 64 - text_width(w), 0, w, (now / 500) % 2 ? C_MAGENTA : rgb(120, 20, 90));
  }
  fb_rect(fb, 0, 6, 64, 1, C_RULE);
  const int rows = 3, top = cur < 1 ? 0 : (cur > n - rows ? (n - rows > 0 ? n - rows : 0) : cur - 1);
  for (int r = 0; r < rows && top + r < n; r++) {
    int i = top + r, y = 9 + r * 8;
    bool sel = i == cur;
    if (sel) fb_rect(fb, 0, y - 1, 64, 7, rgb(28, 36, 60));
    char label[64];
    rgb_t gc;
    glyph_t g;
    if (items[i].kind == MENU_APP_CONTROLLER) {
      g = GLYPH_PAD;
      gc = C_BLUE;
      snprintf(label, sizeof(label), "CONTROLLER TEST");
    } else if (items[i].kind == MENU_APP_PAIR) {
      g = GLYPH_PAD;
      gc = C_PINK;
      snprintf(label, sizeof(label), "PAIR CONTROLLER");
    } else if (items[i].kind == MENU_STOP_SESSION) {
      g = GLYPH_DOT;
      gc = C_RED;
      const session_t* ss = &app->sessions[items[i].session];
      snprintf(label, sizeof(label), "STOP %s", ss->focus[0] ? ss->focus : ss->project[0] ? ss->project : "CLAUDE");
      for (char* c = label; *c; c++) *c = (char)toupper((unsigned char)*c);
    } else if (items[i].kind == MENU_APP_COMPUTERS) {
      g = GLYPH_DOT;
      gc = C_BLUE;
      int nc = 0;
      for (int k = 0; k < APP_MAX_CLIENTS; k++) nc += app->clients[k].used;
      snprintf(label, sizeof(label), "COMPUTERS (%d)", nc);
    } else if (items[i].kind == MENU_APP_SNAKE) {
      g = GLYPH_SPARK;
      gc = rgb(120, 255, 140);
      snprintf(label, sizeof(label), app->snake.state == SNAKE_PAUSED ? "SNAKE (PAUSED %d)" : "SNAKE", app->snake.score);
    } else if (items[i].kind == MENU_APP_LANDER) {
      g = GLYPH_SPARK;
      gc = rgb(80, 220, 255);
      snprintf(label, sizeof(label), app->lander.state == LANDER_PAUSED ? "LANDER (PAUSED %d)" : "LANDER", app->lander.score);
    } else if (items[i].kind == MENU_APP_DUSTRUN) {
      g = GLYPH_SPARK;
      gc = rgb(255, 170, 40);
      snprintf(label, sizeof(label), app->dustrun.state == DUSTRUN_PAUSED ? "DUSTRUN (PAUSED L%d)" : "DUSTRUN", app->dustrun.lap);
    } else if (items[i].kind == MENU_APP_PADSET) {
      g = GLYPH_PAD;
      gc = C_YELLOW;
      snprintf(label, sizeof(label), "CONTROLLER SETTINGS");
    } else if (items[i].kind == MENU_INFO_NETWORK) {
      g = GLYPH_DOT;
      network_label(app, label, sizeof(label), &gc);
    } else {
      const session_t* s = &app->sessions[items[i].session];
      bool needs = session_needs_you(app, items[i].session);
      g = needs ? GLYPH_BANG : s->status == SESS_DONE ? GLYPH_CHECK : s->status == SESS_IDLE ? GLYPH_CHEVRON : GLYPH_SPARK;
      gc = needs ? C_MAGENTA : s->status == SESS_DONE ? C_GREEN : s->status == SESS_IDLE ? C_DIM : C_ORANGE;
      if (!needs && app_session_quiet(s, now)) gc = C_FAINT;  // no news for minutes
      if (s->focus[0]) snprintf(label, sizeof(label), "%s - %s @ %s", s->focus, s->project[0] ? s->project : "?", s->host);
      else snprintf(label, sizeof(label), "%s @ %s", s->project[0] ? s->project : "?", s->host);
    }
    glyph_draw(fb, 1, y, g, gc);
    if (sel) text_ticker(fb, 8, y, 55, label, C_WHITE, now);
    else text_draw_clip(fb, 8, y, label, C_DIM, 8, 63);
  }
  if (top + rows < n) fb_rect(fb, 62, 31, 2, 1, C_DIM);  // more below
}

// CONTROLLER SETTINGS: which controller is on, and which face button confirms (saved per controller kind).
//   ⊞ CONTROLLER             header
//   SWITCH PRO - PRO CONTROLLER   kind + Bluetooth name (green) · or NOT CONNECTED (dim)
//   <    NINTENDO    >       the layout; ←/→ (or △) flips it
//   A YES      B BACK        what the buttons do now, drawn as this controller prints them
static void view_padset(const app_t* app, fb_t* fb, uint32_t now) {
  pad_kind_t k = app_pad_kind(app);
  face_layout_t l = app_face_layout(app, k);
  fb_rect(fb, 0, 0, 64, 7, rgb(15, 45, 70));
  glyph_draw(fb, 1, 1, GLYPH_PAD, C_YELLOW);
  text_draw(fb, 9, 1, "CONTROLLER", C_WHITE);
  char line[64];
  if (app->pad.connected && app->pad_name[0]) snprintf(line, sizeof(line), "%s - %s", padmap_kind_name(k), app->pad_name);
  else if (app->pad.connected) snprintf(line, sizeof(line), "%s", padmap_kind_name(k));
  else snprintf(line, sizeof(line), "NOT CONNECTED - %s", padmap_kind_name(k));
  text_ticker(fb, 0, 9, 64, line, app->pad.connected ? C_GREEN : C_DIM, now);
  const char* name = padmap_layout_name(k, l);
  text_draw(fb, 0, 17, "<", C_DIM);
  text_draw(fb, 61, 17, ">", C_DIM);
  text_draw(fb, (64 - text_width(name)) / 2, 17, name, C_YELLOW);
  role_btn(app, fb, 0, 25, BTN_CROSS, C_BLUE);
  text_draw(fb, 7, 25, "YES", C_WHITE);
  role_btn(app, fb, 32, 25, BTN_CIRCLE, C_RED);
  text_draw(fb, 39, 25, "BACK", C_DIM);
}

// DONE · WHAT NEXT?  Claude finished in a session with "wait for me" (□) on. ↑/↓ choose, ✕ send.
static void view_quick_reply(const app_t* app, const pending_t* p, fb_t* fb, uint32_t now) {
  const session_t* s = &app->sessions[p->session];
  prompt_header(fb, "DONE - NEXT?", C_WHITE, rgb(10, 70, 40), app_pending_count(app) - 1, now);
  char where[64];
  snprintf(where, sizeof(where), "%s @ %s", s->project[0] ? s->project : "?", s->host);
  text_ticker(fb, 0, 8, 64, where, C_FAINT, now);
  const quick_reply_t* q;
  int n = app_quick_replies(&q);
  int cur = p->cursor < n ? p->cursor : 0;
  const int rows = 2, top = cur < rows ? 0 : cur - rows + 1;
  for (int r = 0; r < rows && top + r < n; r++) {
    int i = top + r, y = 16 + r * 8;
    bool sel = i == cur;
    if (sel) fb_rect(fb, 0, y - 1, 64, 7, rgb(28, 36, 60));
    glyph_draw(fb, 1, y, sel ? GLYPH_CHEVRON : GLYPH_DOT, sel ? C_ORANGE : C_FAINT);
    rgb_t c = q[i].instruction ? C_WHITE : C_DIM;
    if (sel) text_ticker(fb, 8, y, 55, q[i].label, c, now);
    else text_draw_clip(fb, 8, y, q[i].label, rgb_dim(c, 45), 8, 63);
  }
  for (int i = 0; i < n; i++) fb_px(fb, 63, 16 + i * 3, i == cur ? C_ORANGE : C_FAINT);  // position in the list
}

void app_render(const app_t* app, fb_t* fb, uint32_t now_ms) {
  fb_clear(fb);
  if (app->pair.state == PAIR_WAITING) {  // on top of everything until ✕ / ○ / timeout
    view_connect(app, fb, now_ms);
    return;
  }
  if (app->view == VIEW_COMPUTERS) {
    view_computers(app, fb, now_ms);
    return;
  }
  if (app->view == VIEW_MENU) {
    view_menu(app, fb, now_ms);
    return;
  }
  if (app->view == VIEW_BOOT) {
    view_boot(app, fb, now_ms);
    return;
  }
  if (app->view == VIEW_NET) {
    view_net(app, fb, now_ms);
    return;
  }
  if (app->view == VIEW_PAIR) {
    view_pair(app, fb, now_ms);
    return;
  }
  if (app->view == VIEW_PADSET) {
    view_padset(app, fb, now_ms);
    return;
  }
  if (app->view == VIEW_SNAKE) {
    pad_kind_t k = app_pad_kind(app);
    char yes = padmap_face_letter(k, app_face_layout(app, k), BTN_CROSS);
    if (!yes) yes = padmap_role_position(app_face_layout(app, k), BTN_CROSS) == BTN_CIRCLE ? 'O' : 'X';
    snake_render(&app->snake, fb, now_ms, app_pending_count(app) > 0, yes);
    return;
  }
  if (app->view == VIEW_LANDER) {
    pad_kind_t k = app_pad_kind(app);
    lander_render(&app->lander, fb, now_ms, app_pending_count(app) > 0,
                  (lander_labels_t){.kind = k, .layout = app_face_layout(app, k)});
    return;
  }
  if (app->view == VIEW_DUSTRUN) {
    pad_kind_t k = app_pad_kind(app);
    dustrun_render(&app->dustrun, fb, now_ms, app_pending_count(app) > 0,
                   (dustrun_labels_t){.kind = k, .layout = app_face_layout(app, k)});
    return;
  }
  if (app->view == VIEW_STOP) {
    view_stop(app, fb, now_ms);
    return;
  }
  if (app->view == VIEW_SETUP) {
    view_setup(app, fb, now_ms);
    return;
  }
  if (app->view == VIEW_DIAG) {
    diag_status_t st = {.wifi_up = !strcmp(app->net_state, "up"), .http_active = false, .report_hz = app->pad_hz};
    view_diag_pad(fb, &app->pad, &st, now_ms);
    return;
  }
  if (app->view == VIEW_PROMPT && app->focus_pending >= 0 && app->pending[app->focus_pending].used) {
    const pending_t* p = &app->pending[app->focus_pending];
    if (p->kind == PEND_PERMISSION) view_permission(app, p, fb, now_ms);
    else if (p->kind == PEND_STOP) view_quick_reply(app, p, fb, now_ms);
    else view_question(app, p, fb, now_ms);
    return;
  }
  view_home(app, fb, now_ms);
  if (app->hint[0] && (int32_t)(app->hint_until - now_ms) > 0) {  // wrap-safe  // short tip over the footer
    fb_rect(fb, 0, 22, 64, 10, rgb(20, 20, 30));
    text_ticker(fb, 0, 24, 64, app->hint, C_YELLOW, now_ms);
  }
}
