// The PS menu: a stack of levels, all drawn alike (header, three rows, the soft highlight on the selected one).
//   HOME      every Claude session (one row each), then the apps (apps/registry.c order)
//   session   OPEN · STOP (while it works) · MODE · NAME
//   MODE      the permission modes; the pick rides on the session's next YES (a hook can't set it any other way)
//   NAME      what you want to see the session as: the big word on its screen (instead of the spinner word):
//             PICK A NAME (~300 suggestions) · TYPE A NAME (letters) · its repo · its branch · NO NAME (automatic)
//             (MENU_LEVEL_WORD; the two pickers are apps/name_pick.c)
//   NETWORK   how this Tidbyt is reachable (✕ = details) · WIFI ON/OFF · SET UP WIFI · FORGET WIFI (rows: apps/network.c)
//   FORGET    FORGET <SSID>? NO (default) / YES
// ↑/↓ move · ✕ choose / drill down · ○ up one level; on HOME, ○ goes back to the screen you came from.
// The selection is remembered per level and follows its item when rows appear or vanish (app_menu_resolve).
// Owns app->menu_* (see app.h).
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "core/app_internal.h"
#include "core/apps/apps.h"
#include "core/log.h"
#include "core/names.h"
#include "core/ui/widgets.h"
#include "core/util.h"

static const char* TAG = "menu";

static const char* const MODE_IDS[] = {"default", "acceptEdits", "plan", "auto"};  // setMode targets (hooks docs)
static const char* const MODE_LABELS[] = {"DEFAULT", "ACCEPT EDITS", "PLAN", "AUTO"};
#define N_MODES ((int)(sizeof(MODE_IDS) / sizeof(MODE_IDS[0])))
// NAME quick picks (MENU_WORD_PICK): arg 0 = no name, and two from the session itself: its repo and its git branch.
// (The fixed words that used to be here are in the suggested names now: core/names.h.)
#define NICK_REPO (-1)
#define NICK_BRANCH (-2)
static const char* nick_text(const session_t* s, int arg) {
  if (arg == NICK_REPO) return s->project;
  if (arg == NICK_BRANCH) return s->branch;
  return "";
}
// The name as stored (upper case, ≤ APP_FOCUS_MAX), to compare a pick with the current one.
static bool nick_is(const session_t* s, int arg) {
  const char* t = nick_text(s, arg);
  size_t i = 0;
  for (; t[i] && i < APP_FOCUS_MAX; i++)
    if (toupper((unsigned char)t[i]) != (unsigned char)s->focus[i]) return false;
  return s->focus[i] == 0;
}

int app_modes(const char* const** ids, const char* const** labels) {
  if (ids) *ids = MODE_IDS;
  if (labels) *labels = MODE_LABELS;
  return N_MODES;
}

// Short name of a Claude Code permission mode, as the home screen's badge shows it.
static const char* mode_short(const char* m) {
  if (!m || !m[0]) return "?";
  if (!strcmp(m, "default")) return "DEFAULT";
  if (!strcmp(m, "acceptEdits")) return "EDITS";
  if (!strcmp(m, "plan")) return "PLAN";
  if (!strcmp(m, "bypassPermissions")) return "BYPASS";
  if (!strcmp(m, "auto")) return "AUTO";
  return m;
}

static bool level_has_session(uint8_t level) {
  return level == MENU_LEVEL_SESSION || level == MENU_LEVEL_MODE || level == MENU_LEVEL_WORD;
}

static bool is_network_kind(menu_kind_t k) { return k >= MENU_NET_STATUS && k <= MENU_FORGET_YES; }

static const session_t* level_session(const app_t* app) {
  int si = app->menu_session;
  return level_has_session(app->menu_level) && si >= 0 && si < APP_MAX_SESSIONS && app->sessions[si].used
             ? &app->sessions[si]
             : NULL;
}

// ---------------------------------------------------------------- rows

int app_menu_items(const app_t* app, menu_item_t* out, int max) {
  int n = 0;
  const int si = app->menu_session;
  const session_t* s = level_session(app);
  switch (app->menu_level) {
    case MENU_LEVEL_SESSION:
      if (!s) break;
      if (n < max) out[n++] = (menu_item_t){.kind = MENU_SESSION_OPEN, .session = si};
      if (n < max) out[n++] = (menu_item_t){.kind = MENU_SESSION_OPEN_BIG, .session = si};  // READ, big letters
      // STOP only while it works and no stop is on its way (then a confirm screen)
      if (sessions_working(s) && !s->stop_requested && n < max) out[n++] = (menu_item_t){.kind = MENU_SESSION_STOP, .session = si};
      if (n < max) out[n++] = (menu_item_t){.kind = MENU_SESSION_MODE, .session = si};
      if (n < max) out[n++] = (menu_item_t){.kind = MENU_SESSION_WORD, .session = si};
      break;
    case MENU_LEVEL_MODE:
      for (int i = 0; s && i < N_MODES && n < max; i++) out[n++] = (menu_item_t){.kind = MENU_MODE_PICK, .session = si, .arg = i};
      break;
    case MENU_LEVEL_WORD:  // NAME
      if (!s) break;
      if (n < max) out[n++] = (menu_item_t){.kind = MENU_WORD_LIST, .session = si};
      if (n < max) out[n++] = (menu_item_t){.kind = MENU_WORD_TYPE, .session = si};
      if (s->project[0] && n < max) out[n++] = (menu_item_t){.kind = MENU_WORD_PICK, .session = si, .arg = NICK_REPO};
      if (s->branch[0] && n < max) out[n++] = (menu_item_t){.kind = MENU_WORD_PICK, .session = si, .arg = NICK_BRANCH};
      if (n < max) out[n++] = (menu_item_t){.kind = MENU_WORD_PICK, .session = si, .arg = 0};  // NO NAME
      break;
    case MENU_LEVEL_NETWORK:
    case MENU_LEVEL_FORGET:
      n = network_menu_items(app, out, max);
      break;
    default:  // HOME
      for (int i = 0; i < APP_MAX_SESSIONS && n < max; i++)
        if (app->sessions[i].used) out[n++] = (menu_item_t){.kind = MENU_SESSION, .session = i};
      for (int i = 0; i < apps_count() && n < max; i++) {
        const app_def_t* a = apps_at(i);
        if (a->menu != MENU_NONE && (!a->in_menu || a->in_menu(app)))
          out[n++] = (menu_item_t){.kind = a->menu, .session = -1};
      }
      break;
  }
  return n;
}

const char* menu_row_id(const menu_item_t* it) {
  static char buf[32];
  switch (it->kind) {
    case MENU_SESSION: return "session";
    case MENU_SESSION_OPEN: return "open";
    case MENU_SESSION_OPEN_BIG: return "open_big";
    case MENU_SESSION_STOP: return "stop";
    case MENU_SESSION_MODE: return "mode";
    case MENU_SESSION_WORD: return "name";
    case MENU_WORD_LIST: return "name:pick";
    case MENU_WORD_TYPE: return "name:type";
    case MENU_MODE_PICK:
      snprintf(buf, sizeof(buf), "mode:%s", it->arg >= 0 && it->arg < N_MODES ? MODE_IDS[it->arg] : "?");
      return buf;
    case MENU_WORD_PICK:
      snprintf(buf, sizeof(buf), "name:%s", it->arg == NICK_REPO ? "repo" : it->arg == NICK_BRANCH ? "branch" : "none");
      return buf;
    case MENU_NET_STATUS: return "net:status";
    case MENU_NET_WIFI: return "net:wifi";
    case MENU_NET_CHOOSE: return "net:choose";
    case MENU_NET_SETUP: return "net:setup";
    case MENU_NET_FORGET: return "net:forget";
    case MENU_FORGET_NO: return "forget:no";
    case MENU_FORGET_YES: return "forget:yes";
    default: break;
  }
  const app_def_t* a = apps_by_menu(it->kind);
  return a ? a->row_id : "?";
}

static bool same_item(const menu_item_t* a, const menu_item_t* b) {
  return a->kind == b->kind && a->session == b->session && a->arg == b->arg;
}

int app_menu_resolve(const app_t* app, const menu_item_t* items, int n) {
  if (n <= 0) return 0;
  int cur = app->menu_cursor < 0 ? 0 : app->menu_cursor >= n ? n - 1 : app->menu_cursor;
  if (app->menu_sel_at < 0 || app->menu_sel_at != app->menu_cursor) return cur;
  if (cur < n && same_item(&items[cur], &app->menu_sel)) return cur;
  for (int i = 0; i < n; i++)
    if (same_item(&items[i], &app->menu_sel)) return i;
  return cur;  // the item is gone (e.g. its session ended): stay on the same row
}

int app_menu_path(const app_t* app, char (*out)[32], int max) {
  int d = 0;
  for (int i = 0; i <= app->menu_depth && d < max; i++) {
    uint8_t level = i < app->menu_depth ? app->menu_stack[i].kind : app->menu_level;
    int si = i < app->menu_depth ? app->menu_stack[i].session : app->menu_session;
    if (level == MENU_LEVEL_HOME) snprintf(out[d++], 32, "home");
    else if (level == MENU_LEVEL_SESSION) {
      const session_t* s = si >= 0 && si < APP_MAX_SESSIONS ? &app->sessions[si] : NULL;
      snprintf(out[d++], 32, "session:%.23s", s && s->used ? (s->project[0] ? s->project : s->id) : "?");
    } else snprintf(out[d++], 32, "%s", level == MENU_LEVEL_MODE      ? "mode"
                                         : level == MENU_LEVEL_WORD    ? "name"
                                         : level == MENU_LEVEL_NETWORK ? "network"
                                                                       : "forget");
  }
  return d;
}

// ---------------------------------------------------------------- the stack

static void menu_remember(app_t* app, const menu_item_t* items, int n) {
  if (app->menu_cursor < 0 || app->menu_cursor >= n) return;
  app->menu_sel = items[app->menu_cursor];
  app->menu_sel_at = app->menu_cursor;
}

// Show `level` with the cursor on the row equal to `want` (or the first row).
static void show_level(app_t* app, menu_level_kind_t level, int si, const menu_item_t* want) {
  app->menu_level = (uint8_t)level;
  app->menu_session = (int8_t)si;
  CORE_PSRAM_BSS static menu_item_t items[APP_MENU_MAX];  // static: shell stack (one per function: they nest)
  int n = app_menu_items(app, items, APP_MENU_MAX);
  app->menu_cursor = 0;
  for (int i = 0; want && i < n; i++)
    if (same_item(&items[i], want)) app->menu_cursor = i;
  app->menu_sel_at = -1;
  menu_remember(app, items, n);
}

static void push(app_t* app, menu_level_kind_t level, int si, const menu_item_t* want) {
  if (app->menu_depth >= APP_MENU_DEPTH) {
    LOG_E(TAG, "menu stack full (%d levels); not opening level %d", APP_MENU_DEPTH, (int)level);
    return;
  }
  app->menu_stack[app->menu_depth++] = (menu_level_t){.kind = app->menu_level, .session = app->menu_session,
                                                     .cursor = app->menu_cursor, .sel_at = app->menu_sel_at,
                                                     .sel = app->menu_sel};
  show_level(app, level, si, want);
  char path[APP_MENU_DEPTH + 1][32];
  int d = app_menu_path(app, path, APP_MENU_DEPTH + 1);
  LOG_I(TAG, "menu ↓ %s (depth %d)", path[d - 1], d);
}

void menu_pop(app_t* app);
static void pop(app_t* app) { menu_pop(app); }

void menu_pop(app_t* app) {
  if (!app->menu_depth) return;
  const menu_level_t* l = &app->menu_stack[--app->menu_depth];
  app->menu_level = l->kind;
  app->menu_session = l->session;
  app->menu_cursor = l->cursor;
  app->menu_sel_at = l->sel_at;
  app->menu_sel = l->sel;
  LOG_I(TAG, "menu ↑ (depth %d)", app->menu_depth + 1);
}

static void reset_to_home(app_t* app) {
  app->menu_depth = 0;
  menu_item_t want = {.kind = MENU_SESSION, .session = app->focus_session};
  show_level(app, MENU_LEVEL_HOME, -1, &want);  // on the session you were looking at, if any
}

void menu_forget_session(app_t* app, int si) {
  bool hit = level_has_session(app->menu_level) && app->menu_session == si;
  for (int i = 0; i < app->menu_depth; i++) hit |= level_has_session(app->menu_stack[i].kind) && app->menu_stack[i].session == si;
  if (!hit) return;
  LOG_I(TAG, "session slot %d is gone: menu back to HOME", si);
  app->menu_depth = 0;
  show_level(app, MENU_LEVEL_HOME, -1, NULL);
}

void menu_open(app_t* app) {
  if (app->view != VIEW_MENU) app->menu_from = app->view;
  reset_to_home(app);
  app->view = VIEW_MENU;
  CORE_PSRAM_BSS static menu_item_t items[APP_MENU_MAX];  // static: shell stack (one per function: they nest)
  int n = app_menu_items(app, items, APP_MENU_MAX);
  LOG_I(TAG, "menu open (%d items, cursor %d, from %s)", n, app->menu_cursor, app_view_name(app->menu_from));
}

void menu_open_network(app_t* app, menu_kind_t want) {
  if (app->view != VIEW_MENU) {
    view_t from = app->view;
    menu_open(app);
    if (from == VIEW_NET) app->menu_from = VIEW_HOME;  // ○ on HOME must not bounce back into NETWORK
  } else {
    reset_to_home(app);
  }
  menu_item_t net = {.kind = MENU_INFO_NETWORK, .session = -1}, w = {.kind = want, .session = -1};
  show_level(app, MENU_LEVEL_HOME, -1, &net);  // HOME's cursor on NETWORK, for ○
  push(app, MENU_LEVEL_NETWORK, -1, &w);
}

void menu_push_forget(app_t* app) {
  menu_item_t no = {.kind = MENU_FORGET_NO, .session = -1};  // the safe answer is selected
  push(app, MENU_LEVEL_FORGET, -1, &no);
}

// ○ on HOME: back to the screen the menu was opened from (an app opens again, e.g. PAIR CONTROLLER searches again).
static void back_out(app_t* app, uint32_t now, fx_list_t* fx) {
  view_t to = app->menu_from;
  const app_def_t* a = apps_by_view(to);
  if (a && a->open) {
    LOG_I(TAG, "menu ○ → back to %s", a->view_name);
    a->open(app, now, fx);
    return;
  }
  if (to == VIEW_PROMPT && app->focus_pending >= 0 && app->pending[app->focus_pending].used) app->view = VIEW_PROMPT;
  else app->view = VIEW_HOME;  // home, or a screen that can't be reopened (STOP?, power-on window, setup, a gone prompt)
  LOG_I(TAG, "menu ○ → back to %s", app_view_name(app->view));
}

static void choose(app_t* app, const menu_item_t* it, uint32_t now, fx_list_t* fx) {
  const app_def_t* a = apps_by_menu(it->kind);
  session_t* s = it->session >= 0 && it->session < APP_MAX_SESSIONS && app->sessions[it->session].used
                     ? &app->sessions[it->session]
                     : NULL;
  if (a) {
    a->open(app, now, fx);
    return;
  }
  if (is_network_kind(it->kind)) {
    network_choose(app, it, now, fx);
    return;
  }
  if (it->kind != MENU_SESSION && !s) return;  // its session just ended (menu_forget_session already moved us)
  switch (it->kind) {
    case MENU_SESSION: {
      menu_item_t open = {.kind = MENU_SESSION_OPEN, .session = it->session};
      push(app, MENU_LEVEL_SESSION, it->session, &open);
      break;
    }
    case MENU_SESSION_OPEN:
    case MENU_SESSION_OPEN_BIG: {  // OPEN: the session screen · OPEN BIG: its words in big letters (READ)
      app->focus_session = it->session;
      app->view = VIEW_HOME;
      app->read_mode = it->kind == MENU_SESSION_OPEN_BIG;
      app->read_since = now;
      int pi = prompts_oldest(app, it->session);  // a waiting prompt still comes first; answering it returns here
      LOG_I(TAG, "menu → session %s/%.8s%s%s", s->host, s->id, app->read_mode ? " (big)" : "",
            pi >= 0 ? " (has a prompt)" : "");
      if (pi >= 0) prompts_open(app, pi);
      break;
    }
    case MENU_SESSION_STOP:
      app->focus_session = it->session;
      app->view = VIEW_STOP;  // STOP CLAUDE?  ✕ stop · ○ back
      LOG_I(TAG, "menu → stop screen for %s/%.8s", s->host, s->id);
      break;
    case MENU_SESSION_MODE: {
      menu_item_t want = {.kind = MENU_MODE_PICK, .session = it->session};
      const char* m = s->mode_next[0] ? s->mode_next : s->mode;
      for (int i = 0; i < N_MODES; i++)
        if (!strcmp(m, MODE_IDS[i])) want.arg = i;
      push(app, MENU_LEVEL_MODE, it->session, &want);
      break;
    }
    case MENU_SESSION_WORD: {  // NAME: the cursor starts on what the name is now (repo / branch), else PICK A NAME
      menu_item_t want = {.kind = MENU_WORD_LIST, .session = it->session};
      if (s->focus[0] && s->branch[0] && nick_is(s, NICK_BRANCH)) want = (menu_item_t){.kind = MENU_WORD_PICK, .session = it->session, .arg = NICK_BRANCH};
      if (s->focus[0] && s->project[0] && nick_is(s, NICK_REPO)) want = (menu_item_t){.kind = MENU_WORD_PICK, .session = it->session, .arg = NICK_REPO};
      push(app, MENU_LEVEL_WORD, it->session, &want);
      break;
    }
    case MENU_WORD_LIST:
      name_list_open(app, it->session, now);
      break;
    case MENU_WORD_TYPE:
      name_keys_open(app, it->session, now);
      break;
    case MENU_MODE_PICK: {
      const char* m = MODE_IDS[it->arg];
      if (!strcmp(s->mode[0] ? s->mode : "default", m)) {
        if (s->mode_next[0]) LOG_I(TAG, "session %.8s: mode change to %s cancelled (already %s)", s->id, s->mode_next, m);
        s->mode_next[0] = 0;
      } else {
        str_copy(s->mode_next, sizeof(s->mode_next), m);
        LOG_I(TAG, "session %.8s: mode %s → %s at Claude's next safe tool step (forced ask) or the next YES",
              s->id, s->mode[0] ? s->mode : "?", m);
      }
      fx_pad(fx, app->lightbar, 60);
      pop(app);
      break;
    }
    case MENU_WORD_PICK:
      app_set_focus(app, s->host, s->id, nick_text(s, it->arg), now);
      fx_pad(fx, app->lightbar, 60);
      pop(app);
      break;
    default: break;
  }
}

void menu_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx) {
  if (level_has_session(app->menu_level) && !level_session(app)) menu_forget_session(app, app->menu_session);
  CORE_PSRAM_BSS static menu_item_t items[APP_MENU_MAX];  // static: shell stack (one per function: they nest)
  int n = app_menu_items(app, items, APP_MENU_MAX);
  int was = app->menu_cursor;
  app->menu_cursor = app_menu_resolve(app, items, n);  // rows may have moved since the last press
  if (app->menu_cursor != was) LOG_I(TAG, "menu: rows moved, selection follows its item (%d → %d)", was, app->menu_cursor);
  if (n && b == BTN_UP) app->menu_cursor = (app->menu_cursor + n - 1) % n;
  else if (n && b == BTN_DOWN) app->menu_cursor = (app->menu_cursor + 1) % n;
  menu_remember(app, items, n);
  if (b == BTN_CIRCLE) {
    if (app->menu_depth) pop(app);
    else back_out(app, now, fx);
  } else if (b == BTN_CROSS && n) {
    menu_item_t it = items[app->menu_cursor];  // a copy: choosing may rebuild the rows
    choose(app, &it, now, fx);
  }
}

// ---------------------------------------------------------------- drawing

static void session_label(const session_t* s, char* label, size_t n) {
  // NAME - REPO:BRANCH @ MACHINE (name and branch when known)
  // Pieces appended with a bound (the row scrolls whatever fits; snprintf here trips -Wformat-truncation).
  const char* parts[] = {s->focus, s->focus[0] ? " - " : "", s->project[0] ? s->project : "?", s->branch[0] ? ":" : "",
                         s->branch, " @ ", s->host};
  if (!n) return;
  size_t k = 0;
  for (size_t p = 0; p < sizeof(parts) / sizeof(parts[0]); p++)
    for (const char* c = parts[p]; *c && k + 1 < n; c++) label[k++] = *c;
  label[k] = 0;
}

static void row_look(const app_t* app, const menu_item_t* it, uint32_t now, char* label, size_t n, glyph_t* g, rgb_t* gc) {
  const app_def_t* a = apps_by_menu(it->kind);
  if (a) {
    a->row(app, label, n, g, gc);
    return;
  }
  if (is_network_kind(it->kind)) {
    network_row_look(app, it, label, n, g, gc);
    for (char* c = label; *c; c++) *c = (char)toupper((unsigned char)*c);
    return;
  }
  const session_t* s = it->session >= 0 && it->session < APP_MAX_SESSIONS ? &app->sessions[it->session] : NULL;
  *g = GLYPH_DOT;
  *gc = C_DIM;
  label[0] = 0;
  if (!s) return;
  switch (it->kind) {
    case MENU_SESSION: {
      bool needs = view_session_needs_you(app, it->session);
      *g = needs ? GLYPH_BANG : s->status == SESS_DONE ? GLYPH_CHECK : s->status == SESS_IDLE ? GLYPH_CHEVRON : GLYPH_SPARK;
      *gc = needs ? C_MAGENTA : s->status == SESS_DONE ? C_GREEN : s->status == SESS_IDLE ? C_DIM : C_ORANGE;
      if (!needs && app_session_quiet(s, now)) *gc = C_FAINT;  // no news for minutes
      session_label(s, label, n);
      break;
    }
    case MENU_SESSION_OPEN: {
      int waiting = prompts_for_session(app, it->session);
      *g = waiting ? GLYPH_BANG : GLYPH_CHEVRON;
      *gc = waiting ? C_MAGENTA : C_ORANGE;
      if (waiting) snprintf(label, n, "OPEN - %d WAITING", waiting);
      else snprintf(label, n, "OPEN");
      break;
    }
    case MENU_SESSION_OPEN_BIG:
      *g = GLYPH_CHEVRON;
      *gc = C_WHITE;
      snprintf(label, n, "OPEN BIG - WHAT CLAUDE SAYS, BIG LETTERS");
      break;
    case MENU_SESSION_STOP:
      *gc = C_RED;
      snprintf(label, n, "STOP CLAUDE");
      break;
    case MENU_SESSION_MODE:
      *g = GLYPH_FF;
      *gc = C_AMBER;
      if (s->mode_next[0]) snprintf(label, n, "MODE %s - %s AT CLAUDE'S NEXT STEP", mode_short(s->mode), mode_short(s->mode_next));
      else snprintf(label, n, "MODE %s", mode_short(s->mode[0] ? s->mode : "default"));
      break;
    case MENU_SESSION_WORD:
      *g = GLYPH_SPARK;
      *gc = C_YELLOW;
      if (s->focus[0]) snprintf(label, n, "NAME %s", s->focus);
      else snprintf(label, n, "NAME");  // none yet: automatic
      break;
    case MENU_MODE_PICK: {
      const char* m = MODE_IDS[it->arg];
      bool now_on = !strcmp(s->mode[0] ? s->mode : "default", m), next = !strcmp(s->mode_next, m);
      *g = next ? GLYPH_FF : now_on ? GLYPH_CHECK : GLYPH_DOT;
      *gc = next ? C_AMBER : now_on ? C_GREEN : C_FAINT;
      snprintf(label, n, next ? "%s - APPLIES AT CLAUDE'S NEXT STEP" : "%s", MODE_LABELS[it->arg]);
      break;
    }
    case MENU_WORD_PICK: {
      bool on = nick_is(s, it->arg);
      *g = on ? GLYPH_CHECK : GLYPH_DOT;
      *gc = on ? C_GREEN : C_FAINT;
      if (it->arg == NICK_REPO) snprintf(label, n, "%s - REPO", s->project);
      else if (it->arg == NICK_BRANCH) snprintf(label, n, "%s - BRANCH", s->branch);
      else snprintf(label, n, "NO NAME - AUTOMATIC");
      break;
    }
    case MENU_WORD_LIST:
      *g = GLYPH_SPARK;
      *gc = C_YELLOW;
      snprintf(label, n, "PICK A NAME - %d IDEAS", NAME_SUGGESTION_COUNT);
      break;
    case MENU_WORD_TYPE:
      *g = GLYPH_CHEVRON;
      *gc = C_YELLOW;
      snprintf(label, n, "TYPE A NAME");
      break;
    default: break;
  }
  for (char* c = label; *c; c++) *c = (char)toupper((unsigned char)*c);
}

void menu_render(const app_t* app, fb_t* fb, uint32_t now) {
  CORE_PSRAM_BSS static menu_item_t items[APP_MENU_MAX];  // static: shell stack (one per function: they nest)
  int n = app_menu_items(app, items, APP_MENU_MAX);
  int cur = app_menu_resolve(app, items, n);  // follows the selected item if rows moved
  // header: ✸ HOME / ✸ <SESSION> / ✸ MODE / ✸ NAME, and how many prompts wait (anywhere)
  int waiting = app_pending_count(app);
  char w[8] = "";
  if (waiting) snprintf(w, sizeof(w), "%d!", waiting);
  int right = waiting ? 64 - text_width(w) - 2 : 64;
  glyph_draw(fb, 0, 0, GLYPH_SPARK, C_ORANGE);
  const session_t* s = level_session(app);
  if (app->menu_level == MENU_LEVEL_NETWORK || app->menu_level == MENU_LEVEL_FORGET) {
    char title[48];
    if (app->menu_level == MENU_LEVEL_NETWORK) snprintf(title, sizeof(title), "NETWORK");
    else snprintf(title, sizeof(title), "FORGET WIFI?");  // the YES row names the network
    for (char* c = title; *c; c++) *c = (char)toupper((unsigned char)*c);
    text_draw_clip(fb, 7, 0, title, C_WHITE, 7, right);
  } else if (app->menu_level == MENU_LEVEL_HOME || !s) {
    text_draw(fb, 7, 0, "HOME", C_WHITE);
  } else {
    char title[48];
    const char* who = s->focus[0] ? s->focus : s->project[0] ? s->project : "CLAUDE";
    if (app->menu_level == MENU_LEVEL_SESSION) snprintf(title, sizeof(title), "%s", who);
    else snprintf(title, sizeof(title), "%s", app->menu_level == MENU_LEVEL_MODE ? "MODE" : "NAME");
    for (char* c = title; *c; c++) *c = (char)toupper((unsigned char)*c);
    text_draw_clip(fb, 7, 0, title, C_WHITE, 7, right);
  }
  if (waiting) text_draw(fb, 64 - text_width(w), 0, w, (now / 500) % 2 ? C_MAGENTA : rgb(120, 20, 90));
  fb_rect(fb, 0, 6, 64, 1, C_RULE);
  const int rows = 3, top = cur < 1 ? 0 : (cur > n - rows ? (n - rows > 0 ? n - rows : 0) : cur - 1);
  for (int r = 0; r < rows && top + r < n; r++) {
    int i = top + r, y = 9 + r * 8;
    bool sel = i == cur;
    if (sel) fb_rect(fb, 0, y - 1, 64, 7, C_SELECT);
    char label[64];
    rgb_t gc = C_DIM;
    glyph_t g = GLYPH_DOT;
    row_look(app, &items[i], now, label, sizeof(label), &g, &gc);
    glyph_draw(fb, 1, y, g, gc);
    if (sel) text_ticker(fb, 8, y, 55, label, C_WHITE, now);
    else text_draw_clip(fb, 8, y, label, C_DIM, 8, 63);
  }
  if (top + rows < n) fb_rect(fb, 62, 31, 2, 1, C_DIM);  // more below
}
