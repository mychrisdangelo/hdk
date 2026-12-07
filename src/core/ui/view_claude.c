// Claude views: home (session carousel), permission prompt, question picker. Implements app_render().
#include <stdio.h>
#include <string.h>

#include "core/app.h"
#include "core/ui/text.h"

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

static rgb_t status_rgb(sess_status_t s) {
  switch (s) {
    case SESS_IDLE: return C_BLUE;
    case SESS_THINKING: return C_ORANGE;
    case SESS_TOOL: return C_AMBER;
    case SESS_NEEDS_YOU: return C_MAGENTA;
    case SESS_DONE: return C_GREEN;
  }
  return C_DIM;
}

static void status_label(const session_t* s, char* out, size_t n) {
  switch (s->status) {
    case SESS_IDLE: snprintf(out, n, "IDLE"); break;
    case SESS_THINKING: snprintf(out, n, "THINKING"); break;
    case SESS_TOOL: snprintf(out, n, "%s", s->tool[0] ? s->tool : "TOOL"); break;
    case SESS_NEEDS_YOU: snprintf(out, n, "NEEDS YOU"); break;
    case SESS_DONE: snprintf(out, n, "DONE"); break;
  }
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

static void view_empty(const app_t* app, fb_t* fb, uint32_t now) {
  glyph_draw(fb, 29, 3, GLYPH_SPARK, (now / 400) % 2 ? C_ORANGE : rgb(150, 70, 25));
  text_draw(fb, 20, 11, "CLAUDE", C_ORANGE);
  text_draw(fb, 4, 19, "NO SESSIONS", C_DIM);
  text_ticker(fb, 0, 26, 64, app->transport[0] ? "CONNECT A CLAUDE CODE SESSION" : "", C_FAINT, now);
}

// Claude Code's permission mode as a short coloured badge (like the terminal's "⏵⏵ auto mode on").
static const char* mode_badge(const char* m, rgb_t* c) {
  if (!m[0] || !strcmp(m, "default")) return NULL;
  if (!strcmp(m, "auto")) { *c = C_AMBER; return "AUTO"; }
  if (!strcmp(m, "acceptEdits")) { *c = rgb(175, 135, 255); return "EDITS"; }
  if (!strcmp(m, "plan")) { *c = rgb(72, 200, 200); return "PLAN"; }
  if (!strcmp(m, "bypassPermissions")) { *c = C_RED; return "BYPASS"; }
  *c = C_DIM;
  return m;  // unknown future mode: show it raw (the font upper-cases)
}

// "22S" / "3M" / "2H" — time since the turn started, like the terminal spinner's "(22s · …)".
static void fmt_elapsed(uint32_t ms, char* out, size_t n) {
  uint32_t s = ms / 1000;
  if (s < 60) snprintf(out, n, "%uS", (unsigned)s);
  else if (s < 3600) snprintf(out, n, "%uM", (unsigned)(s / 60));
  else snprintf(out, n, "%uH", (unsigned)(s / 3600));
}

static void view_home(const app_t* app, fb_t* fb, uint32_t now) {
  int si = app->focus_session;
  if (si < 0 || !app->sessions[si].used) {
    view_empty(app, fb, now);
    return;
  }
  const session_t* s = &app->sessions[si];
  int total, pos = ordinal(app, si, &total);
  char buf[48];
  // row 0: project · mode badge
  rgb_t mc;
  const char* badge = mode_badge(s->mode, &mc);
  int bw = badge ? text_width(badge) : 0;
  if (badge) text_draw(fb, 64 - bw, 0, badge, mc);
  text_ticker(fb, 0, 0, 64 - (bw ? bw + 3 : 0), s->project[0] ? s->project : "SESSION", C_WHITE, now);
  fb_rect(fb, 0, 6, 64, 1, C_FAINT);
  // row 1: status icon + label · elapsed while working
  rgb_t sc = status_rgb(s->status);
  bool working = s->status == SESS_THINKING || s->status == SESS_TOOL || s->status == SESS_NEEDS_YOU;
  bool pulse = working && (now / 300) % 2;
  glyph_t g = s->status == SESS_DONE ? GLYPH_CHECK : s->status == SESS_NEEDS_YOU ? GLYPH_BANG : GLYPH_SPARK;
  glyph_draw(fb, 0, 9, g, pulse ? rgb_dim(sc, 50) : sc);
  int ew = 0;
  if (working) {
    char el[12];
    fmt_elapsed(now > s->turn_ms ? now - s->turn_ms : 0, el, sizeof(el));
    ew = text_width(el);
    text_draw(fb, 64 - ew, 9, el, C_DIM);
  }
  status_label(s, buf, sizeof(buf));
  text_ticker(fb, 7, 9, 57 - (ew ? ew + 2 : 0), buf, sc, now);
  // row 2: detail ticker
  text_ticker(fb, 0, 16, 64, s->detail, C_DIM, now);
  // row 3: host (+ subagents) · background tasks · waiting prompts
  int right = 64;
  int waiting = app_pending_count(app);
  if (waiting) {
    snprintf(buf, sizeof(buf), "%d!", waiting);
    right -= text_width(buf);
    text_draw(fb, right, 23, buf, (now / 500) % 2 ? C_MAGENTA : rgb(120, 20, 90));
    right -= 3;
  }
  if (s->bg_tasks > 0) {
    snprintf(buf, sizeof(buf), "%dBG", s->bg_tasks);
    right -= text_width(buf);
    text_draw(fb, right, 23, buf, C_BLUE);
    right -= 3;
  }
  if (s->subagents) snprintf(buf, sizeof(buf), "%s +%dAG", s->host, s->subagents);
  else snprintf(buf, sizeof(buf), "%s", s->host);
  text_ticker(fb, 0, 23, right, buf, C_FAINT, now);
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
  char title[40];
  snprintf(title, sizeof(title), "ALLOW %s?", p->tool[0] ? p->tool : "TOOL");
  prompt_header(fb, title, C_PINK, (now / 600) % 2 ? rgb(58, 15, 51) : rgb(42, 10, 37), app_pending_count(app) - 1, now);
  text_ticker(fb, 0, 9, 64, p->detail[0] ? p->detail : "(no details)", C_WHITE, now);
  const session_t* s = &app->sessions[p->session];
  char who[48];
  snprintf(who, sizeof(who), "%s @ %s", s->project[0] ? s->project : "?", s->host);
  text_ticker(fb, 0, 16, 64, who, C_DIM, now);
  glyph_draw(fb, 0, 25, GLYPH_CROSS, C_BLUE);
  text_draw(fb, 7, 25, (app->held & BTN_R2) && p->suggestions_json ? "ALWAYS" : "YES", C_BLUE);
  glyph_draw(fb, 34, 25, GLYPH_TRIANGLE, C_GREEN);
  text_draw(fb, 41, 25, "NO", C_GREEN);
  glyph_draw(fb, 59, 25, GLYPH_CIRCLE, C_FAINT);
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
  glyph_draw(fb, 0, 27, GLYPH_CROSS, C_BLUE);
  text_draw(fb, 7, 27, q->multi ? "PICK" : "OK", C_BLUE);
  if (q->multi) {
    glyph_draw(fb, 26, 27, GLYPH_SQUARE, C_PINK);
    text_draw(fb, 33, 27, "SEND", C_PINK);
  }
  glyph_draw(fb, 59, 27, GLYPH_TRIANGLE, C_FAINT);
}

void app_render(const app_t* app, fb_t* fb, uint32_t now_ms) {
  fb_clear(fb);
  if (app->view == VIEW_PROMPT && app->focus_pending >= 0 && app->pending[app->focus_pending].used) {
    const pending_t* p = &app->pending[app->focus_pending];
    if (p->kind == PEND_PERMISSION) view_permission(app, p, fb, now_ms);
    else view_question(app, p, fb, now_ms);
    return;
  }
  view_home(app, fb, now_ms);
}
