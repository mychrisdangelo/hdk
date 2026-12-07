// COMPUTERS: the computers you approved on the controller (core/pairing.c owns the list and the tokens).
// ↑/↓ select · □ renames it (the letter keyboard, apps/name_pick.c) · △ then △ removes it (its key stops working) ·
// ○ back. The selected row also says what it is: CLAUDE CODE (its hooks were heard) / BROWSER, since this restart.
#include <ctype.h>
#include <stdio.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/pairing.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.computers";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_DOT;
  *c = C_BLUE;
  snprintf(label, n, "COMPUTERS (%d)", pair_client_count(app));
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)now;
  (void)fx;
  app->view = VIEW_COMPUTERS;
  app->computers_cursor = 0;
  app->computers_armed = false;
  LOG_I(TAG, "menu → computers (%d approved)", pair_client_count(app));
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  int idx[APP_MAX_CLIENTS], n = 0;
  for (int i = 0; i < APP_MAX_CLIENTS; i++)
    if (app->clients[i].used) idx[n++] = i;
  if (app->computers_cursor >= n) app->computers_cursor = n ? n - 1 : 0;
  if (b == BTN_CIRCLE) {
    app->computers_armed = false;
    menu_open(app);
  } else if (b == BTN_SQUARE && n) {
    app->computers_armed = false;
    computer_rename_open(app, idx[app->computers_cursor], now);
  } else if (b == BTN_TRIANGLE && n && !app->computers_armed) {
    app->computers_armed = true;
    LOG_I(TAG, "computers: remove '%s'? (△ again)", app->clients[idx[app->computers_cursor]].name);
  } else if (b == BTN_TRIANGLE && n) {
    app->computers_armed = false;
    pair_forget(app, idx[app->computers_cursor], fx);
    if (app->computers_cursor > 0 && app->computers_cursor >= n - 1) app->computers_cursor--;
  } else {
    app->computers_armed = false;
    if (n && b == BTN_UP) app->computers_cursor = (app->computers_cursor + n - 1) % n;
    if (n && b == BTN_DOWN) app->computers_cursor = (app->computers_cursor + 1) % n;
  }
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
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
      if (sel) fb_rect(fb, 0, y - 1, 64, 7, C_SELECT);
      char name[64];
      int ci = idx[first + r];
      uint8_t u = app->client_used[ci];
      const char* what = (u & CLIENT_USED_HOOKS) && (u & CLIENT_USED_PAGE) ? " - CLAUDE CODE + BROWSER"
                         : (u & CLIENT_USED_HOOKS)                         ? " - CLAUDE CODE"
                         : (u & CLIENT_USED_PAGE)                          ? " - BROWSER"
                                                                           : "";
      snprintf(name, sizeof(name), "%s%s", app->clients[ci].name, sel ? what : "");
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
  if (!n) {
    glyph_draw(fb, 0, 25, GLYPH_CIRCLE, C_RED);
    text_draw(fb, 7, 25, "BACK", C_FAINT);
    return;
  }
  char foot[96];
  snprintf(foot, sizeof(foot), "%s RENAME - %s REMOVE - %s BACK", ui_role_name(app, BTN_SQUARE),
           ui_role_name(app, BTN_TRIANGLE), ui_role_name(app, BTN_CIRCLE));
  text_ticker(fb, 0, 25, 64, foot, C_FAINT, now);
}

const app_def_t APP_COMPUTERS = {
    .view = VIEW_COMPUTERS,
    .menu = MENU_APP_COMPUTERS,
    .view_name = "computers",
    .row_id = "computers",
    .row = row,
    .open = open,
    .press = press,
    .render = render,
};
