// Menu apps: everything on the PS menu after the Claude sessions. One file per app in this folder, each
// defining one app_def_t; apps/registry.c lists them in menu order.
//
// Adding an app (e.g. a game):
//   1. app.h: a view (VIEW_TETRIS) and a menu row kind (MENU_APP_TETRIS); its state as a struct field of app_t
//   2. apps/tetris.c: `const app_def_t APP_TETRIS = {...}` — open / press / tick / render (+ leave if it holds
//      a resource), drawing with core/ui/widgets.h
//   3. apps/registry.c: one line in APPS[]
//   4. a test + a golden frame (test/test_app), and planning.md §0b
// ○ inside an app should go back to the menu (menu_open); PS always opens the menu (app.c handles it).
#pragma once
#include <stddef.h>

#include "core/app.h"
#include "core/app_internal.h"
#include "core/ui/fb.h"
#include "core/ui/text.h"

typedef struct {
  view_t view;            // the screen it owns
  menu_kind_t menu;       // its row kind on the PS menu
  const char* view_name;  // /api/v1/state "view" while it's on screen
  const char* row_id;     // /api/v1/state "menu_row" while its row is selected
  bool (*in_menu)(const app_t* app);  // NULL = always listed
  // its menu row: label (upper case), glyph and glyph colour
  void (*row)(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c);
  void (*open)(app_t* app, uint32_t now, fx_list_t* fx);  // ✕ on its row: sets app->view (+ effects)
  void (*leave)(app_t* app, fx_list_t* fx);               // NULL ok: the view moved away, however that happened
  void (*press)(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx);  // NULL: presses ignored
  void (*tick)(app_t* app, uint32_t now, fx_list_t* fx);  // NULL ok: only called while it's on screen
  void (*hidden_tick)(app_t* app, uint32_t now);           // NULL ok: every tick while another screen is up
                                                           // (games pause here: a prompt or PS took the screen)
  void (*render)(const app_t* app, fb_t* fb, uint32_t now);
  // NULL ok: a button on PLAYER 2's controller (roles via its own layout). Only two-player games set it.
  void (*press2)(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx);
} app_def_t;

extern const app_def_t APP_CONTROLLER_TEST, APP_PAIR_CONTROLLER, APP_SNAKE, APP_LANDER, APP_DUSTRUN, APP_PRISM, APP_DIGDASH, APP_PUCK, APP_SAVER, APP_WIFI_PICK, APP_WIFI_KEYS, APP_COMPUTERS, APP_NETWORK,
    APP_CONTROLLER_SETTINGS, APP_WIFI_SETUP, APP_ABOUT, APP_NAME_KEYS, APP_NAME_LIST, APP_SETTINGS;

int apps_count(void);
const app_def_t* apps_at(int i);             // menu order
const app_def_t* apps_by_view(view_t v);     // NULL: not an app's view (Claude, menu, boot)
const app_def_t* apps_by_menu(menu_kind_t k);
