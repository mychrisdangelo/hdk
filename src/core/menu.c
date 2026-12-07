// The PS menu: your Claude sessions, then the apps (apps/registry.c order). ↑/↓ select, ✕ open, ○ back.
// Owns app->menu_cursor / menu_sel / menu_sel_at.
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "core/app_internal.h"
#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "menu";

int app_menu_items(const app_t* app, menu_item_t* out, int max) {
  int n = 0;
  for (int i = 0; i < APP_MAX_SESSIONS && n < max; i++)
    if (app->sessions[i].used) out[n++] = (menu_item_t){.kind = MENU_SESSION, .session = i};
  // STOP: only here, only for the session you're looking at, only while it works (then a confirm screen).
  const session_t* fs = app->focus_session >= 0 && app->sessions[app->focus_session].used ? &app->sessions[app->focus_session] : NULL;
  if (fs && (fs->status == SESS_THINKING || fs->status == SESS_TOOL) && !fs->stop_requested && n < max)
    out[n++] = (menu_item_t){.kind = MENU_STOP_SESSION, .session = app->focus_session};
  for (int i = 0; i < apps_count() && n < max; i++) {
    const app_def_t* a = apps_at(i);
    if (a->menu != MENU_NONE && (!a->in_menu || a->in_menu(app))) out[n++] = (menu_item_t){.kind = a->menu, .session = -1};
  }
  return n;
}

const char* menu_row_id(const menu_item_t* it) {
  if (it->kind == MENU_SESSION) return "session";
  if (it->kind == MENU_STOP_SESSION) return "stop";
  const app_def_t* a = apps_by_menu(it->kind);
  return a ? a->row_id : "?";
}

int app_menu_resolve(const app_t* app, const menu_item_t* items, int n) {
  if (n <= 0) return 0;
  int cur = app->menu_cursor < 0 ? 0 : app->menu_cursor >= n ? n - 1 : app->menu_cursor;
  if (app->menu_sel_at < 0 || app->menu_sel_at != app->menu_cursor) return cur;
  if (cur < n && items[cur].kind == app->menu_sel.kind && items[cur].session == app->menu_sel.session) return cur;
  for (int i = 0; i < n; i++)
    if (items[i].kind == app->menu_sel.kind && items[i].session == app->menu_sel.session) return i;
  return cur;  // the item is gone (e.g. its session ended): stay on the same row
}

static void menu_remember(app_t* app, const menu_item_t* items, int n) {
  if (app->menu_cursor < 0 || app->menu_cursor >= n) return;
  app->menu_sel = items[app->menu_cursor];
  app->menu_sel_at = app->menu_cursor;
}

void menu_forget_session(app_t* app, int si) { (void)app, (void)si; }

void menu_open(app_t* app) {
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(app, items, APP_MENU_MAX);
  app->menu_cursor = 0;
  for (int i = 0; i < n; i++)
    if (items[i].kind == MENU_SESSION && items[i].session == app->focus_session) app->menu_cursor = i;
  app->view = VIEW_MENU;
  menu_remember(app, items, n);
  LOG_I(TAG, "menu open (%d items, cursor %d)", n, app->menu_cursor);
}

void menu_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx) {
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(app, items, APP_MENU_MAX);
  int was = app->menu_cursor;
  app->menu_cursor = app_menu_resolve(app, items, n);  // rows may have moved since the last press
  if (app->menu_cursor != was) LOG_I(TAG, "menu: rows moved, selection follows its item (%d → %d)", was, app->menu_cursor);
  if (b == BTN_UP) app->menu_cursor = (app->menu_cursor + n - 1) % n;
  else if (b == BTN_DOWN) app->menu_cursor = (app->menu_cursor + 1) % n;
  menu_remember(app, items, n);
  if (b == BTN_CIRCLE) app->view = VIEW_HOME;
  else if (b == BTN_CROSS) {
    const menu_item_t* it = &items[app->menu_cursor];
    const app_def_t* a = apps_by_menu(it->kind);
    if (a) {
      a->open(app, now, fx);
    } else if (it->kind == MENU_STOP_SESSION) {
      app->focus_session = it->session;
      app->view = VIEW_STOP;  // STOP CLAUDE?  ✕ stop · ○ back
      LOG_I(TAG, "menu → stop screen for %s/%.8s", app->sessions[it->session].host, app->sessions[it->session].id);
    } else {
      app->focus_session = it->session;
      app->view = VIEW_HOME;
      int pi = prompts_oldest(app, it->session);
      LOG_I(TAG, "menu → session %s/%.8s%s", app->sessions[it->session].host, app->sessions[it->session].id,
            pi >= 0 ? " (has a prompt)" : "");
      if (pi >= 0) prompts_open(app, pi);
    }
  }
}

void menu_render(const app_t* app, fb_t* fb, uint32_t now) {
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
    if (sel) fb_rect(fb, 0, y - 1, 64, 7, C_SELECT);
    char label[64];
    rgb_t gc = C_DIM;
    glyph_t g = GLYPH_DOT;
    const app_def_t* a = apps_by_menu(items[i].kind);
    if (a) {
      a->row(app, label, sizeof(label), &g, &gc);
    } else if (items[i].kind == MENU_STOP_SESSION) {
      g = GLYPH_DOT;
      gc = C_RED;
      const session_t* ss = &app->sessions[items[i].session];
      snprintf(label, sizeof(label), "STOP %s", ss->focus[0] ? ss->focus : ss->project[0] ? ss->project : "CLAUDE");
      for (char* c = label; *c; c++) *c = (char)toupper((unsigned char)*c);
    } else {
      const session_t* s = &app->sessions[items[i].session];
      bool needs = view_session_needs_you(app, items[i].session);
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
