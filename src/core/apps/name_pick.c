// NAME a Claude session on the Tidbyt (PS → session → NAME). The name is what you see the session as from across the
// room: the big word on its screen instead of the spinner word ("" = automatic again). Two ways to choose one:
//
//   VIEW_NAME_KEYS  TYPE A NAME: a letter keyboard, upper case only (the LED font has no lower case)
//                   d-pad move · ✕ type (on ✓: save) · □ delete · OPTIONS save · ○ cancel        (≤ APP_FOCUS_MAX)
//   VIEW_NAME_LIST  PICK A NAME: the suggested names (core/names.h, ~300, A-Z), the current one big in the middle
//                   ↑/↓ one name · ←/→ or L1/R1 the previous / next letter · ✕ pick · ○ back
//
// Both start from the session's current name and come back to the menu's NAME level (○) or its session level
// (saved). The session is held by id: if it ends meanwhile, nothing is saved and the menu goes HOME.
//
// The same keyboard renames a COMPUTER (PS → COMPUTERS → □ RENAME, computer_rename_open): up to 23 characters, saved
// with pair_rename, back to COMPUTERS either way. Held by slot + approval number: if it's forgotten meanwhile, nothing
// is saved. An empty name keeps the old one (a computer always has a name).
#include <stdio.h>
#include <string.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/names.h"
#include "core/pairing.h"
#include "core/ui/widgets.h"
#include "core/util.h"

static const char* TAG = "app.name";

#define KEY_COLS 10
#define KEY_ROWS 4
#define KEY_DONE '\x01'  // the ✓ key: save
static const char* const KEYS[KEY_ROWS] = {"ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ .-\x01", "0123456789"};

static client_t* edited_computer(app_t* app) {
  int i = app->name_edit.client;
  if (i < 0 || i >= APP_MAX_CLIENTS || !app->clients[i].used || app->clients[i].seq != app->name_edit.client_seq)
    return NULL;
  return &app->clients[i];
}

static session_t* edited_session(app_t* app) {
  for (int i = 0; i < APP_MAX_SESSIONS; i++)
    if (app->sessions[i].used && !strcmp(app->sessions[i].id, app->name_edit.id)) return &app->sessions[i];
  return NULL;
}

static const session_t* edited_session_c(const app_t* app) { return edited_session((app_t*)app); }

static bool remember_session(app_t* app, int si) {
  if (si < 0 || si >= APP_MAX_SESSIONS || !app->sessions[si].used) return false;
  str_copy(app->name_edit.host, sizeof(app->name_edit.host), app->sessions[si].host);
  str_copy(app->name_edit.id, sizeof(app->name_edit.id), app->sessions[si].id);
  return true;
}

// Back to the menu: saved → the session's level (like the other pickers); cancelled → the NAME level.
static void back_to_menu(app_t* app, bool saved) {
  app->view = VIEW_MENU;
  if (saved && app->menu_level == MENU_LEVEL_WORD) menu_pop(app);
}

static void save_computer(app_t* app, const char* name, fx_list_t* fx) {
  app->view = VIEW_COMPUTERS;
  client_t* c = edited_computer(app);
  if (!c) {
    LOG_W(TAG, "the computer was removed while it was being renamed: nothing saved");
    return;
  }
  if (!name[0]) {
    LOG_I(TAG, "empty name: computer keeps its name '%s'", c->name);
    return;
  }
  if (pair_rename(app, app->name_edit.client, name, fx)) fx_pad(fx, app->lightbar, 60);
}

static void save(app_t* app, const char* name, uint32_t now, fx_list_t* fx) {
  if (app->name_edit.computer) {
    save_computer(app, name, fx);
    return;
  }
  session_t* s = edited_session(app);
  if (!s) {
    LOG_W(TAG, "session %.8s ended while it was being named: nothing saved", app->name_edit.id);
    menu_forget_session(app, app->menu_session);
    app->view = VIEW_MENU;
    return;
  }
  app_set_focus(app, s->host, s->id, name, now);
  LOG_I(TAG, "session %.8s named '%s' on the Tidbyt", s->id, s->focus[0] ? s->focus : "(automatic)");
  fx_pad(fx, app->lightbar, 60);  // the little rumble every menu pick gives
  back_to_menu(app, true);
}

// ---------------------------------------------------------------- TYPE A NAME

static bool key_ok(char c) {
  for (int r = 0; r < KEY_ROWS; r++)
    if (c != KEY_DONE && strchr(KEYS[r], c)) return true;
  return false;
}

void name_keys_open(app_t* app, int si, uint32_t now) {
  (void)now;
  if (!remember_session(app, si)) return;
  const char* cur = app->sessions[si].focus;
  app->name_edit.len = 0;
  for (; *cur && app->name_edit.len < APP_FOCUS_MAX; cur++)  // start from the current name (what the keys can type)
    if (key_ok(*cur)) app->name_edit.buf[app->name_edit.len++] = *cur;
  app->name_edit.buf[app->name_edit.len] = 0;
  app->name_edit.kx = app->name_edit.ky = 0;
  app->name_edit.typed = false;
  app->name_edit.max = APP_FOCUS_MAX;
  app->name_edit.computer = false;
  app->view = VIEW_NAME_KEYS;
  LOG_I(TAG, "type a name for session %.8s (starts as '%s')", app->sessions[si].id, app->name_edit.buf);
}

void computer_rename_open(app_t* app, int slot, uint32_t now) {
  (void)now;
  if (slot < 0 || slot >= APP_MAX_CLIENTS || !app->clients[slot].used) return;
  app->name_edit.computer = true;
  app->name_edit.client = (int8_t)slot;
  app->name_edit.client_seq = app->clients[slot].seq;
  app->name_edit.max = APP_CLIENT_NAME_MAX;
  app->name_edit.len = 0;
  for (const char* cur = app->clients[slot].name; *cur && app->name_edit.len < APP_CLIENT_NAME_MAX; cur++) {
    char c = *cur >= 'a' && *cur <= 'z' ? (char)(*cur - 32) : *cur;  // the keys are upper case (the LED font)
    if (key_ok(c)) app->name_edit.buf[app->name_edit.len++] = c;
  }
  app->name_edit.buf[app->name_edit.len] = 0;
  app->name_edit.kx = app->name_edit.ky = 0;
  app->name_edit.typed = false;
  app->view = VIEW_NAME_KEYS;
  LOG_I(TAG, "rename computer '%s' on the Tidbyt (starts as '%s')", app->clients[slot].name, app->name_edit.buf);
}

static void keys_press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  if (app->name_edit.computer ? !edited_computer(app) : !edited_session(app)) {
    save(app, "", now, fx);  // logs + goes back (HOME for a session, COMPUTERS for a computer)
    return;
  }
  app->name_edit.typed = true;
  switch (b) {
    case BTN_LEFT: app->name_edit.kx = (uint8_t)((app->name_edit.kx + KEY_COLS - 1) % KEY_COLS); break;
    case BTN_RIGHT: app->name_edit.kx = (uint8_t)((app->name_edit.kx + 1) % KEY_COLS); break;
    case BTN_UP: app->name_edit.ky = (uint8_t)((app->name_edit.ky + KEY_ROWS - 1) % KEY_ROWS); break;
    case BTN_DOWN: app->name_edit.ky = (uint8_t)((app->name_edit.ky + 1) % KEY_ROWS); break;
    case BTN_CROSS: {
      char c = KEYS[app->name_edit.ky][app->name_edit.kx];
      if (c == KEY_DONE) {
        save(app, app->name_edit.buf, now, fx);
        break;
      }
      if (c == ' ' && (!app->name_edit.len || app->name_edit.buf[app->name_edit.len - 1] == ' ')) break;  // no leading / double spaces
      if (app->name_edit.len >= app->name_edit.max) {
        LOG_I(TAG, "name full (%d characters)", app->name_edit.max);
        break;
      }
      app->name_edit.buf[app->name_edit.len++] = c;
      app->name_edit.buf[app->name_edit.len] = 0;
      break;
    }
    case BTN_SQUARE:
      if (app->name_edit.len) app->name_edit.buf[--app->name_edit.len] = 0;
      break;
    case BTN_OPTIONS: save(app, app->name_edit.buf, now, fx); break;
    case BTN_CIRCLE:
      LOG_I(TAG, "typing a name cancelled");
      if (app->name_edit.computer) app->view = VIEW_COMPUTERS;
      else back_to_menu(app, false);
      break;
    default: break;
  }
}

static void keys_render(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(70, 55, 10));
  // the name so far (the end in view) + a blinking cursor; until the first press, how it works scrolls beside it
  int n = app->name_edit.len, first = n > 14 ? n - 14 : 0;
  if (app->name_edit.computer && !app->name_edit.typed && n > 8) {
    // a computer's name is often long: until the first press, the whole line says what this is and how it works
    char hint[200];
    snprintf(hint, sizeof(hint), "RENAME %s - %s TYPE - %s DELETE - %s SAVE - %s CANCEL", app->name_edit.buf,
             ui_role_name(app, BTN_CROSS), ui_role_name(app, BTN_SQUARE), ui_role_name(app, BTN_OPTIONS),
             ui_role_name(app, BTN_CIRCLE));
    text_ticker(fb, 1, 1, 62, hint, C_YELLOW, now);
  } else {
    int x = text_draw(fb, 1, 1, app->name_edit.buf + first, C_WHITE);
    if ((now / 500) % 2 && n < app->name_edit.max) fb_rect(fb, x, 5, 3, 1, C_YELLOW);  // the cursor
    int rest = x + 5;
    if (!app->name_edit.typed && rest < 52) {
      char hint[160];
      snprintf(hint, sizeof(hint), "%s - %s TYPE - %s DELETE - %s SAVE - %s CANCEL",
               app->name_edit.computer ? "RENAME COMPUTER" : "TYPE A NAME", ui_role_name(app, BTN_CROSS),
               ui_role_name(app, BTN_SQUARE), ui_role_name(app, BTN_OPTIONS), ui_role_name(app, BTN_CIRCLE));
      text_ticker(fb, rest, 1, 63 - rest, hint, C_YELLOW, now);
    } else if (!n) {
      // saving nothing = the spinner word again (a session) / the old name stays (a computer)
      text_draw(fb, 6, 1, app->name_edit.computer ? "KEEP OLD NAME" : "AUTOMATIC", C_FAINT);
    }
  }
  for (int ky = 0; ky < KEY_ROWS; ky++)
    for (int kx = 0; kx < KEY_COLS; kx++) {
      char c = KEYS[ky][kx];
      int x = 2 + kx * 6, y = 8 + ky * 6;
      bool sel = kx == app->name_edit.kx && ky == app->name_edit.ky;
      if (sel) fb_rect(fb, x - 1, y - 1, 5, 7, C_SELECT);
      rgb_t col = c == KEY_DONE ? C_GREEN : (c >= '0' && c <= '9') ? C_YELLOW : C_WHITE;
      if (!sel) col = rgb_dim(col, 55);
      if (c == KEY_DONE) {
        glyph_draw(fb, x - 1, y, GLYPH_CHECK, col);
      } else if (c == ' ') {
        fb_rect(fb, x, y + 4, 3, 1, col);  // space: a little bar
      } else {
        char s[2] = {c, 0};
        text_draw(fb, x, y, s, col);
      }
      if (sel) fb_rect(fb, x - 1, y + 5, 5, 1, C_WHITE);
    }
  if (app_pending_count(app) > 0) glyph_draw(fb, 59, 1, GLYPH_BANG, (now / 500) % 2 ? C_MAGENTA : rgb(120, 20, 90));
  (void)edited_session_c;
}

// ---------------------------------------------------------------- PICK A NAME

static int first_with_letter(char c) {
  for (int i = 0; i < NAME_SUGGESTION_COUNT; i++)
    if (NAME_SUGGESTIONS[i][0] >= c) return i;
  return 0;
}

void name_list_open(app_t* app, int si, uint32_t now) {
  (void)now;
  if (!remember_session(app, si)) return;
  const char* cur = app->sessions[si].focus;
  int at = -1;
  for (int i = 0; i < NAME_SUGGESTION_COUNT && at < 0; i++)
    if (!strcmp(NAME_SUGGESTIONS[i], cur)) at = i;
  if (at < 0) {  // not one of ours: start at its first letter (or the repo's), so similar names are near
    char c = cur[0] ? cur[0] : app->sessions[si].project[0];
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    at = c >= 'A' && c <= 'Z' ? first_with_letter(c) : 0;
  }
  app->name_edit.pick = (int16_t)at;
  app->view = VIEW_NAME_LIST;
  LOG_I(TAG, "pick a name for session %.8s (%d suggestions, starting at %s)", app->sessions[si].id,
        NAME_SUGGESTION_COUNT, NAME_SUGGESTIONS[at]);
}

// The first name of the next (+1) / previous (-1) letter, wrapping.
static int jump_letter(int at, int dir) {
  char c = NAME_SUGGESTIONS[at][0];
  if (dir > 0) {
    for (int i = at + 1; i < NAME_SUGGESTION_COUNT; i++)
      if (NAME_SUGGESTIONS[i][0] != c) return i;
    return 0;
  }
  int start = at;  // the start of this letter; from there, the start of the one before
  while (start > 0 && NAME_SUGGESTIONS[start - 1][0] == c) start--;
  int prev = start > 0 ? start - 1 : NAME_SUGGESTION_COUNT - 1;
  char pc = NAME_SUGGESTIONS[prev][0];
  while (prev > 0 && NAME_SUGGESTIONS[prev - 1][0] == pc) prev--;
  return prev;
}

static void list_press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  if (!edited_session(app)) {
    save(app, "", now, fx);
    return;
  }
  int n = NAME_SUGGESTION_COUNT, at = app->name_edit.pick;
  switch (b) {
    case BTN_UP: at = (at + n - 1) % n; break;
    case BTN_DOWN: at = (at + 1) % n; break;
    case BTN_LEFT:
    case BTN_L1: at = jump_letter(at, -1); break;
    case BTN_RIGHT:
    case BTN_R1: at = jump_letter(at, +1); break;
    case BTN_CROSS: save(app, NAME_SUGGESTIONS[at], now, fx); return;
    case BTN_CIRCLE:
      LOG_I(TAG, "picking a name cancelled");
      back_to_menu(app, false);
      return;
    default: return;
  }
  app->name_edit.pick = (int16_t)at;
}

// The 3x5 font at 2x (6x10 glyphs, 8 px apart): eight letters fill the panel.
static void draw_2x(fb_t* fb, int x, int y, const char* s, rgb_t c) {
  CORE_PSRAM_BSS static fb_t tmp;  // static: the shell's stack is small; render runs on one task
  fb_clear(&tmp);
  int w = text_draw(&tmp, 0, 0, s, c);
  for (int py = 0; py < TEXT_H; py++)
    for (int px = 0; px < w && px < FB_W; px++) {
      rgb_t p = fb_get(&tmp, px, py);
      if (!p.r && !p.g && !p.b) continue;
      fb_rect(fb, x + px * 2, y + py * 2, 2, 2, p);
    }
}

static void list_render(const app_t* app, fb_t* fb, uint32_t now) {
  int n = NAME_SUGGESTION_COUNT, at = app->name_edit.pick;
  if (at < 0 || at >= n) at = 0;
  // header: how to use it, and the letter you're on (yellow, right)
  fb_rect(fb, 0, 0, 64, 7, rgb(70, 55, 10));
  char hint[160], letter[2] = {NAME_SUGGESTIONS[at][0], 0};
  snprintf(hint, sizeof(hint), "PICK A NAME - UP/DOWN - %s/%s LETTER - %s PICK - %s BACK", ui_role_name(app, BTN_L1),
           ui_role_name(app, BTN_R1), ui_role_name(app, BTN_CROSS), ui_role_name(app, BTN_CIRCLE));
  text_ticker(fb, 1, 1, 55, hint, C_DIM, now);
  fb_rect(fb, 57, 0, 7, 7, rgb(110, 85, 10));
  text_draw(fb, 59, 1, letter, C_WHITE);
  // the neighbours, dim, above and below the pick
  const char* prev = NAME_SUGGESTIONS[(at + n - 1) % n];
  const char* next = NAME_SUGGESTIONS[(at + 1) % n];
  text_draw(fb, (64 - text_width(prev)) / 2, 8, prev, C_FAINT);
  text_draw(fb, (64 - text_width(next)) / 2, 27, next, C_FAINT);
  // the pick, big, centred; green check if it's the session's name already
  const char* name = NAME_SUGGESTIONS[at];
  int w = text_width(name) * 2;
  const session_t* s = edited_session_c(app);
  bool current = s && !strcmp(s->focus, name);
  draw_2x(fb, (64 - w) / 2, 15, name, current ? C_GREEN : C_WHITE);
  if (app_pending_count(app) > 0) glyph_draw(fb, 0, 8, GLYPH_BANG, (now / 500) % 2 ? C_MAGENTA : rgb(120, 20, 90));
}

// Leaving for anything but the menu (PS opened HOME, a prompt): nothing to clean up, nothing saved.
static void leave(app_t* app, fx_list_t* fx) {
  (void)fx;
  if (app->view != VIEW_MENU) LOG_I(TAG, "naming closed without saving (%s)", app_view_name(app->view));
}

static bool never(const app_t* app) {
  (void)app;
  return false;
}

const app_def_t APP_NAME_KEYS = {
    .view = VIEW_NAME_KEYS,
    .menu = MENU_NONE,
    .view_name = "name_keys",
    .row_id = "name_keys",
    .in_menu = never,
    .press = keys_press,
    .leave = leave,
    .render = keys_render,
};

const app_def_t APP_NAME_LIST = {
    .view = VIEW_NAME_LIST,
    .menu = MENU_NONE,
    .view_name = "name_list",
    .row_id = "name_list",
    .in_menu = never,
    .press = list_press,
    .leave = leave,
    .render = list_render,
};
