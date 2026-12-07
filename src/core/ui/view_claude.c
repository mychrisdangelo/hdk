// The Claude app's screens: home (one session, terminal-style), the empty screen, permission prompt, question
// picker, DONE - NEXT? quick replies and STOP CLAUDE?. Other apps draw themselves (core/apps/*.c).
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "core/app_internal.h"
#include "core/claude/said.h"
#include "core/ui/widgets.h"
#include "core/util.h"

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
//   WAITING FOR CLAUDE CODE  (scrolls; with no controller: + where the web page's Remote is)
//   USB / 192.168.1.42 / WIFI JOINING...   how Claude Code reaches this Tidbyt
//   PS = MENU                the way out to the other apps
static void view_empty(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(60, 25, 10));
  glyph_draw(fb, 1, 1, GLYPH_SPARK, (now / 600) % 2 ? C_ORANGE : rgb(150, 70, 25));
  text_draw(fb, 8, 1, "CLAUDE", C_ORANGE);
  // No controller: point at the web page's Remote, which drives everything (the address is on the line below).
  char wait[96];
  if (app->pad.connected) snprintf(wait, sizeof(wait), "WAITING FOR CLAUDE CODE");
  else if (app->net_ip[0])
    snprintf(wait, sizeof(wait), "WAITING FOR CLAUDE CODE - NO CONTROLLER? OPEN HTTP://%s IN A BROWSER", app->net_ip);
  else snprintf(wait, sizeof(wait), "WAITING FOR CLAUDE CODE - NO CONTROLLER? THE WEB PAGE OVER USB HAS A REMOTE");
  text_ticker(fb, 0, 9, 64, wait, C_WHITE, now);
  char where[80];
  rgb_t wc = C_BLUE;
  if (app->net_ip[0]) snprintf(where, sizeof(where), "%s  %s", app->net_ip, app->net_host);  // IP first: fits unscrolled
  else if (!strcmp(app->net_state, "joining")) snprintf(where, sizeof(where), "USB - WIFI JOINING...");
  else if (!strcmp(app->net_state, "off")) {
    snprintf(where, sizeof(where), "USB ONLY - %s", app->wifi_enabled ? "NO WIFI" : "WIFI OFF");
    wc = C_AMBER;
  }
  else if (!strcmp(app->net_state, "setup")) {
    snprintf(where, sizeof(where), "USB - WIFI SETUP ON");
    wc = C_YELLOW;
  } else snprintf(where, sizeof(where), "USB");
  text_ticker(fb, 0, 17, 64, where, wc, now);
  char menu[24];
  snprintf(menu, sizeof(menu), "%s = MENU", ui_role_name(app, BTN_PS));
  int mw = text_draw(fb, 0, 25, menu, C_FAINT);
  // which Tidbyt this is (two on one network), right-aligned when it fits beside the menu hint
  if (app->unit_id[0] && mw + 4 + text_width(app->unit_id) <= 64)
    text_draw(fb, 64 - text_width(app->unit_id), 25, app->unit_id, C_DIM);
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

// Spinner words, like the terminal's "✻ Churning… (1m 41s)": one per turn, stable for the whole turn. These two
// screens (the session screen and READ) show the word, never the session's NAME (that's for menus and lists).
static const char* spinner_word(uint32_t turn_ms) {
  static const char* W[] = {"CHURNING", "PONDERING", "TINKERING", "BREWING", "NOODLING", "CRAFTING", "SCHEMING",
                            "MUSING", "WHIRRING", "CONJURING", "COGITATING", "RUMINATING", "PERCOLATING", "SIMMERING",
                            "MARINATING", "CRUNCHING", "HATCHING", "FORGING", "MULLING", "BAKING", "STEWING",
                            "PUTTERING", "SCHLEPPING", "FINAGLING", "MOSEYING", "VIBING", "HUSTLING", "SHUCKING",
                            "SPINNING", "COALESCING", "DELIBERATING", "RAZZMATAZZING", "RETICULATING", "TRANSMUTING",
                            "IDEATING", "SYNTHESIZING", "HERDING", "SMOOSHING", "MANIFESTING", "CEREBRATING"};
  return W[(turn_ms / 7) % (sizeof(W) / sizeof(W[0]))];
}

// "CHURNING..." for a working turn (the font has no "…").
static const char* spinner_text(uint32_t turn_ms, char* buf, size_t n) {
  snprintf(buf, n, "%s...", spinner_word(turn_ms));
  return buf;
}


// Home: one session, laid out like the Claude Code terminal.
//   ✽ TINKERING   1M41S        spinner (orange) · or ✓ DONE (green) · ❯ READY (idle)
//   ⏺ BASH PIO TEST -E…        current tool + what it's doing · or the prompt / last message
//   HDK @ MACBOOK        2!    project @ machine · waiting prompts
//   ───────────────────────
//   ⏵⏵ AUTO · 1 SHELL          mode (amber) · background shells (cyan), like the terminal footer
void view_claude_home(const app_t* app, fb_t* fb, uint32_t now) {
  int si = app->focus_session;
  if (si < 0 || !app->sessions[si].used) {
    view_empty(app, fb, now);
    return;
  }
  const session_t* s = &app->sessions[si];
  int total, pos = ordinal(app, si, &total);
  char buf[64];
  bool working = s->status == SESS_THINKING || s->status == SESS_TOOL || s->status == SESS_NEEDS_YOU;
  // ✕ lit next to DONE = the Tidbyt can send Claude a reply (DONE · NEXT?); a waiting prompt takes ✕ first
  bool next = prompts_poll_for_session(app, si) >= 0 && !app_pending_count(app);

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
    else {
      char sw[24];
      text_ticker(fb, 7, 0, 57 - ew - 2, s->status == SESS_NEEDS_YOU ? "NEEDS YOU" : spinner_text(s->turn_ms, sw, sizeof(sw)),
                  sc, now);
    }
  } else if (app_session_error_showing(s, now)) {  // the turn ended on an API error (StopFailure)
    fb_rect(fb, 1, 1, 3, 3, (now / 400) % 2 ? rgb_dim(C_RED, 55) : C_RED);  // ■
    text_ticker(fb, 7, 0, 57, s->error, C_RED, now);
  } else if (s->stop_outcome == STOP_DONE) {
    fb_rect(fb, 1, 1, 3, 3, C_RED);  // ■
    text_draw(fb, 7, 0, "STOPPED", C_RED);
  } else if (s->status == SESS_DONE) {
    glyph_draw(fb, 0, 0, GLYPH_CHECK, C_GREEN);
    text_ticker(fb, 7, 0, next ? 49 : 57, s->stop_outcome == STOP_TOO_LATE ? "FINISHED FIRST" : "DONE",
                C_GREEN, now);
    if (next) ui_role_btn(app, fb, 59, 0, BTN_CROSS, C_GREEN);
  } else {
    glyph_draw(fb, 0, 0, GLYPH_CHEVRON, C_DIM);
    text_draw(fb, 7, 0, "READY", C_DIM);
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
  // REPO:BRANCH @ MACHINE +2AG - CLAUDE'S AI TITLE  (branch / title when our hook command sent them)
  char row2[176], where[64], ag[12] = "";  // 63 + " @ " + 19 + 11 + " - " + 63 fits
  if (s->branch[0]) snprintf(where, sizeof(where), "%s:%s", s->project[0] ? s->project : "?", s->branch);
  else snprintf(where, sizeof(where), "%s", s->project[0] ? s->project : "?");
  if (s->subagents) snprintf(ag, sizeof(ag), " +%dAG", s->subagents);
  if (s->title[0]) snprintf(row2, sizeof(row2), "%s @ %s%s - %s", where, s->host, ag, s->title);
  else snprintf(row2, sizeof(row2), "%s @ %s%s", where, s->host, ag);
  text_ticker(fb, 0, 14, right, row2, C_FAINT, now);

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
    // "SHELL" unless a task we know by name is something else (a subagent, a monitor…): then "TASK"
    bool shells = true;
    for (int i = 0; i < s->n_bg && i < HOOK_MAX_BG; i++) shells = shells && (!s->bg[i].type[0] || !strcmp(s->bg[i].type, "shell"));
    snprintf(buf, sizeof(buf), "%d %s%s", s->bg_tasks, shells ? "SHELL" : "TASK", s->bg_tasks == 1 ? "" : "S");
    text_draw(fb, x, 24, buf, C_CYAN);
    x += text_width(buf);
  }
  // △ READ: the big-letter view of what Claude said, bottom right when the footer has room
  if (x <= 64 - 21 - 3) {
    ui_role_btn(app, fb, 64 - 21, 24, BTN_TRIANGLE, C_DIM);
    text_draw(fb, 64 - 15, 24, "READ", C_DIM);
  }


  // "esc to interrupt" → "✕ STOP" while working, when there's room (like the terminal footer). ✕ opens
  // STOP CLAUDE?; ○ is "back" (it said ○ STOP until the grammar changed). Not while it needs you: ✕ opens the prompt.
  if ((s->status == SESS_THINKING || s->status == SESS_TOOL) && !s->stop_requested && !app_session_quiet(s, now)) {
    int hx = 64 - 21;
    bool room = true;
    if (badge) room = 6 + text_width(badge) + (s->bg_tasks > 0 ? 5 + 8 * 4 : 0) < hx - 2;
    else if (s->bg_tasks > 0) room = 8 * 4 < hx - 2;
    if (room) {
      (void)hx;  // no STOP hint here: stopping lives in the session submenu (PS → session → STOP CLAUDE), never one button away
    }
  }

  // bottom: which session you're on — only when there is more than one
  if (total > 1)
    for (int i = 0; i < total && i < 12; i++) fb_rect(fb, i * 5, 31, 3, 1, i == pos ? C_ORANGE : C_FAINT);
}

// ---------------------------------------------------------------- READ (△): a teleprompter of the latest exchange
//   ✽ CHURNING...       YOU 2!   state glyph · spinner word / NEEDS YOU / DONE / READY · YOU (while your prompt
//   MERGE THE RESET          ┃     is on top) · n/N · waiting
//   ·························┃   one script: your prompt (cyan), a faint rule, Claude's latest words (warm white),
//   MERGING THE              ╹   word-wrapped 5x7 rows scrolling UP 1 px at a time: hold 2 s on the first rows, again
//                                on Claude's first row, 3 s on the last, fade, loop. Rows dim at the edges; new words
//                                slide in and the script restarts from the part that changed. Progress tick, right.
#define READ_TOP 7        // the text area: rows READ_TOP..31 (25 px: three 8 px rows + 1 px of air on top)
#define READ_PITCH 8      // 7 px glyphs + 1 px between rows
#define READ_WRAP 61      // px per row: x 0..60; 61-62 blank, 63 = the progress tick
#define READ_BOLD false   // bold: 1 px heavier strokes, but only ~8 letters a row
#define READ_MAX_LINES 64 // the whole script: your prompt + the rule + Claude's words (each ≤ 256 chars ≈ 30 rows)
#define READ_YOU_MAX 31   // your rows at most (leaves room for the rule and Claude's)
#define READ_LOOP_FADE_MS 300u  // the end of a lap fades out, the next one fades in
#define READ_VIEW_H (3 * READ_PITCH - 1)  // 23: three rows (y 8..30); the end lines up like the start

enum { PART_YOU, PART_RULE, PART_CLAUDE, PART_STATUS /* what it is doing: nothing said yet */, PART_EMPTY };
static const rgb_t READ_YOU_C = {120, 215, 235}, READ_YOU_DIM = {60, 140, 160};

const char* claude_read_text(const session_t* s, said_by_t* by) {
  if (s->said[0]) {
    *by = SAID_CLAUDE;
    return s->said;
  }
  *by = SAID_NONE;  // Claude hasn't said anything yet: what it's doing, cleaned the same way
  CORE_PSRAM_BSS static char line[APP_SAID_MAX];  // static: small task stack; rendering is single-threaded
  said_clean(line, sizeof(line), s->detail);
  return line;
}

static uint32_t read_step_ms(int speed) { return speed <= 0 ? 200u : speed == 1 ? 125u : 50u; }  // 5 · 8 · 20 px/s

int claude_read_scroll(int content_h, int part_y, bool from_part, uint32_t t, int speed, int* fade_pct) {
  int range = content_h > READ_VIEW_H ? content_h - READ_VIEW_H : 0;
  if (fade_pct) *fade_pct = 100;
  if (!range) return 0;  // fits: holds still
  if (part_y <= 0 || part_y >= range) part_y = 0;  // no second stop (or it coincides with the end)
  const uint32_t step = read_step_ms(speed);
  const uint32_t to_part = APP_READ_HOLD_START_MS + (uint32_t)part_y * step;  // when the second stop begins
  const uint32_t hold_part = part_y ? APP_READ_HOLD_START_MS : 0;
  const uint32_t lap = to_part + hold_part + (uint32_t)(range - part_y) * step + APP_READ_HOLD_END_MS;
  if (from_part && part_y) t += to_part;  // new words from Claude: start on its first row
  uint32_t tt = t % lap;
  if (fade_pct && t >= lap && tt < READ_LOOP_FADE_MS) *fade_pct = (int)(tt * 100 / READ_LOOP_FADE_MS);  // next lap in
  if (fade_pct && lap - tt <= READ_LOOP_FADE_MS) *fade_pct = (int)((lap - tt) * 100 / READ_LOOP_FADE_MS);  // lap out
  if (tt < APP_READ_HOLD_START_MS) return 0;
  if (tt < to_part) return (int)((tt - APP_READ_HOLD_START_MS) / step);
  if (tt < to_part + hold_part) return part_y;
  uint32_t off = (uint32_t)part_y + (tt - to_part - hold_part) / step;
  return off > (uint32_t)range ? range : (int)off;
}

// A row's brightness by where it is: full inside the text area, dimmer the more of it is cut off at the top
// (leaving) or the bottom (arriving).
static int row_pct(int y) {
  int cut = 0;
  if (y < READ_TOP + 1) cut = READ_TOP + 1 - y;
  if (y + TEXT_BIG_H > 32) cut = y + TEXT_BIG_H - 32;
  int p = 100 - cut * 13;
  return p < 12 ? 12 : p;
}

// The READ header's word, like the terminal's status line: the turn's spinner word while Claude works
// ("CHURNING..."), NEEDS YOU, DONE, or READY. Never the session's NAME or a folder name.
const char* claude_read_title(const session_t* s, char* buf, size_t n) {
  switch (s->status) {
    case SESS_NEEDS_YOU: return "NEEDS YOU";
    case SESS_THINKING:
    case SESS_TOOL: return spinner_text(s->turn_ms, buf, n);
    case SESS_DONE: return "DONE";
    default: return "READY";
  }
}

int claude_read_script(const session_t* s, read_row_t* rows, int max, int* part_y) {
  said_by_t by;
  const char* claude = claude_read_text(s, &by);
  CORE_PSRAM_BSS static uint16_t st[READ_MAX_LINES];
  CORE_PSRAM_BSS static uint8_t ln[READ_MAX_LINES];
  int n = 0, you_max = max - 2 < READ_YOU_MAX ? max - 2 : READ_YOU_MAX;
  if (part_y) *part_y = 0;
  if (s->you[0] && you_max > 0) {
    int k = text_wrap_big(s->you, READ_WRAP, READ_BOLD, st, ln, you_max);
    for (int i = 0; i < k; i++) rows[n++] = (read_row_t){s->you + st[i], ln[i], PART_YOU};
  }
  if (claude[0] && n < max && (by == SAID_CLAUDE || !n)) {  // the status line only when nothing was said at all
    if (n) rows[n++] = (read_row_t){"", 0, PART_RULE};
    if (part_y && n) *part_y = n * READ_PITCH;
    int k = text_wrap_big(claude, READ_WRAP, READ_BOLD, st, ln, max - n < READ_MAX_LINES ? max - n : READ_MAX_LINES);
    for (int i = 0; i < k; i++) rows[n++] = (read_row_t){claude + st[i], ln[i], by == SAID_CLAUDE ? PART_CLAUDE : PART_STATUS};
  }
  return n;
}

void view_claude_read(const app_t* app, fb_t* fb, uint32_t now) {
  int si = app->focus_session;
  if (si < 0 || !app->sessions[si].used) {
    view_empty(app, fb, now);
    return;
  }
  const session_t* s = &app->sessions[si];
  int total, pos = ordinal(app, si, &total);
  bool working = s->status == SESS_THINKING || s->status == SESS_TOOL || s->status == SESS_NEEDS_YOU;

  // the script: your prompt, a rule, Claude's words (or what it's doing; or NOTHING SAID YET)
  CORE_PSRAM_BSS static read_row_t rows[READ_MAX_LINES];
  int part_y = 0, nrows = claude_read_script(s, rows, READ_MAX_LINES, &part_y);
  if (!nrows) rows[nrows++] = (read_row_t){"NOTHING SAID YET", 16, PART_EMPTY};
  int content_h = nrows * READ_PITCH - 1;

  // timing: from when it last changed (or you opened / switched to it); restart from the part that changed
  uint32_t anchor = app->read_since;
  bool from_part = false;
  if (s->you_ms && (int32_t)(s->you_ms - anchor) > 0) anchor = s->you_ms;
  if (s->said_ms && (int32_t)(s->said_ms - anchor) > 0) {
    anchor = s->said_ms;
    from_part = true;  // Claude's words are the newest: start on them (your prompt comes round on the next lap)
  }
  uint32_t since = (int32_t)(now - anchor) > 0 ? now - anchor : 0;
  int fade = 100;
  int off = claude_read_scroll(content_h, part_y, from_part, since, app->set.text_speed, &fade);
  int slide = 0;  // new words: they slide down into place and fade in
  uint32_t changed = s->you_ms;
  if (s->said_ms && (!changed || (int32_t)(s->said_ms - changed) > 0)) changed = s->said_ms;
  if (changed && (int32_t)(now - changed) >= 0 && now - changed < APP_READ_SLIDE_MS) {
    uint32_t dt = now - changed;
    slide = -(int)(((uint32_t)APP_READ_SLIDE_MS - dt) * 6 / APP_READ_SLIDE_MS);
    int f = (int)(dt * 100 / APP_READ_SLIDE_MS);
    if (f < fade) fade = f;
  }
  int top = off / READ_PITCH < nrows ? off / READ_PITCH : nrows - 1;
  bool you_on_top = rows[top].part == PART_YOU;

  // header: state glyph · spinner word · [YOU] [n/N] [n!]
  rgb_t sc = s->status == SESS_NEEDS_YOU ? C_MAGENTA : working ? C_ORANGE : s->status == SESS_DONE ? C_GREEN : C_DIM;
  if (s->status == SESS_DONE) glyph_draw(fb, 0, 0, GLYPH_CHECK, C_GREEN);
  else if (working)
    glyph_draw(fb, 0, 0, s->status == SESS_NEEDS_YOU ? GLYPH_BANG : GLYPH_SPARK, (now / 300) % 2 ? rgb_dim(sc, 55) : sc);
  else glyph_draw(fb, 0, 0, GLYPH_CHEVRON, C_DIM);
  int right = 64;
  int waiting = app_pending_count(app);
  if (waiting) {
    char w[16];  // sized for any int: GCC -Wformat-truncation on the device build
    snprintf(w, sizeof(w), "%d!", waiting > 9 ? 9 : waiting);
    right -= text_width(w);
    text_draw(fb, right, 0, w, (now / 500) % 2 ? C_MAGENTA : rgb(120, 20, 90));
    right -= 3;
  }
  if (total > 1) {
    char n[24];  // sized for any two ints (device -Wformat-truncation)
    snprintf(n, sizeof(n), "%d/%d", pos + 1, total);
    right -= text_width(n);
    text_draw(fb, right, 0, n, C_FAINT);
    right -= 3;
  }
  // the word: spinner word / NEEDS YOU / DONE / READY; short of room, "SCHLEPPING..." loses its dots, not letters
  char tw[24], fit[24];
  const char* title = claude_read_title(s, tw, sizeof(tw));
  str_copy(fit, sizeof(fit), title);
  for (size_t n = strlen(fit); n > 0 && fit[n - 1] == '.';) fit[--n] = 0;
  // YOU: the rows on top are your prompt (cyan); Claude's words (warm white) carry no label. The word comes first:
  // YOU only shows if the word still fits whole beside it (never a clipped "NEEDS" next to a cyan YOU)
  const int you_w = text_width("YOU") + 3;
  if (you_on_top && text_width(fit) <= right - 7 - you_w) {
    right -= you_w;
    text_draw(fb, right + 3, 0, "YOU", READ_YOU_DIM);
  }
  if (text_width(title) > right - 7) title = fit;
  text_ticker(fb, 7, 0, right - 7, title, sc, now);

  // the rows: you soft cyan, Claude warm white, a status line grey, the rule faint
  for (int i = 0; i < nrows; i++) {
    int y = READ_TOP + 1 + i * READ_PITCH - off + slide;
    if (y + TEXT_BIG_H <= READ_TOP || y >= 32) continue;
    int pct = row_pct(y) * fade / 100;
    const read_row_t* r = &rows[i];
    if (r->part == PART_RULE) {  // between your prompt and Claude's words: a dotted rule at mid-row
      rgb_t rc = rgb_dim(rgb(70, 70, 85), pct);
      for (int x = 0; x < READ_WRAP; x += 2)
        if (y + 3 >= READ_TOP && y + 3 < 32) fb_px(fb, x, y + 3, rc);
      continue;
    }
    rgb_t c = r->part == PART_YOU ? READ_YOU_C : r->part == PART_CLAUDE ? rgb(255, 238, 220)
              : r->part == PART_STATUS ? rgb(140, 140, 155) : C_FAINT;
    text_draw_big(fb, 0, y, r->text, r->len, rgb_dim(c, pct), READ_BOLD, READ_TOP, 32);
  }

  // progress: a thin track on the right edge with a tick for where the visible rows are
  if (content_h > READ_VIEW_H) {
    int track = 32 - READ_TOP, tick = track * READ_VIEW_H / content_h;
    if (tick < 3) tick = 3;
    int ty = READ_TOP + (track - tick) * off / (content_h - READ_VIEW_H);
    fb_rect(fb, 63, READ_TOP, 1, track, rgb(30, 30, 38));
    fb_rect(fb, 63, ty, 1, tick, you_on_top ? READ_YOU_DIM : rgb(170, 110, 60));
  }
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
  ui_role_btn(app, fb, 0, 27, BTN_CROSS, C_BLUE);
  text_draw(fb, 7, 27, q->multi ? "PICK" : "OK", C_BLUE);
  if (q->multi) {
    ui_role_btn(app, fb, 26, 27, BTN_SQUARE, C_PINK);
    text_draw(fb, 33, 27, "SEND", C_PINK);
  }
  ui_role_btn(app, fb, 59, 27, BTN_TRIANGLE, C_FAINT);
}

bool view_session_needs_you(const app_t* app, int si) {
  for (int i = 0; i < APP_MAX_PENDING; i++)
    if (app->pending[i].used && app->pending[i].session == si) return true;
  return false;
}

// STOP CLAUDE?  ✕ stop (at Claude's next step) · ○ back. Reached only by ✕ on a working session.
void view_claude_stop(const app_t* app, fb_t* fb, uint32_t now) {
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
  ui_role_btn(app, fb, 2, 25, BTN_CROSS, C_BLUE);
  text_draw(fb, 8, 25, "STOP", C_RED);
  ui_role_btn(app, fb, 34, 25, BTN_CIRCLE, C_RED);
  text_draw(fb, 40, 25, "BACK", C_DIM);
}

// DONE · NEXT?  A finished session's Stop poll (✕ on its home screen). ↑/↓ choose, ✕ send, ○ back.
void view_claude_next(const app_t* app, const poll_t* p, fb_t* fb, uint32_t now) {
  const session_t* s = &app->sessions[p->session];
  prompt_header(fb, "DONE - NEXT?", C_WHITE, rgb(10, 70, 40), app_pending_count(app), now);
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

void view_claude_prompt(const app_t* app, const pending_t* p, fb_t* fb, uint32_t now) {
  if (p->kind == PEND_PERMISSION) view_permission(app, p, fb, now);
  else view_question(app, p, fb, now);
}
