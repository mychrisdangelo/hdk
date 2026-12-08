// HOCKEY on the PS menu (the game: core/puck.c). Player 1 = the main controller (app->pad), player 2 = the
// second one (app->pad2, its presses via press2) or the computer when there's none. Only PS / Home on player 1
// leaves (the match pauses); OPTIONS on either pauses.
#include <stdio.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.puck";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_DOT;
  *c = rgb(60, 140, 255);
  const puck_t* p = &app->puck;
  if (p->state == PUCK_PAUSED) snprintf(label, n, "HOCKEY (%d-%d)", p->score[0], p->score[1]);
  else snprintf(label, n, app_has_player2(app) ? "HOCKEY (2P)" : "HOCKEY");
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  puck_t* p = &app->puck;
  puck_set_cpu(p, !app_has_player2(app));
  if (p->state == PUCK_TITLE || p->state == PUCK_OVER || !p->rng) puck_reset(p, (p->rng ^ 0x2545f491u) + now);
  app->view = VIEW_PUCK;
  fx_pad(fx, 0xeb3c3c, 0);               // player 1 = red
  if (app_has_player2(app)) fx_pad2(fx, 0x3c8cff, 80);  // player 2 = blue, a little hello
  LOG_I(TAG, "menu → hockey (%s, %d-%d, player 2 = %s)", p->state == PUCK_PAUSED ? "paused" : "title", p->score[0],
        p->score[1], app_has_player2(app) ? app->pad2_name : "computer");
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)fx;
  puck_press(&app->puck, 0, b, now);
}

static void press2(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)fx;
  puck_press(&app->puck, 1, b, now);
}

static void tick(app_t* app, uint32_t now, fx_list_t* fx) {
  puck_t* p = &app->puck;
  puck_set_cpu(p, !app_has_player2(app) && !app->remote2_held);  // the Remote holding P2's d-pad = a person too
  puck_set_input(p, 0, app_held_roles(app, now), app->pad.connected ? app->pad.lx : 0, app->pad.connected ? app->pad.ly : 0);
  puck_set_input(p, 1, app_held2_roles(app, now), app->pad2.connected ? app->pad2.lx : 0, app->pad2.connected ? app->pad2.ly : 0);
  int ev = puck_tick(p, now);
  bool p2 = app_has_player2(app);
  if (ev & PUCK_EV_OVER) {  // the winner gets the long buzz
    if (p->winner == 0) fx_pad(fx, 0xeb3c3c, 600);
    else if (p2) fx_pad2(fx, 0x3c8cff, 600);
  } else if (ev & (PUCK_EV_GOAL1 | PUCK_EV_GOAL2)) {  // a goal: both feel it
    fx_pad(fx, 0xeb3c3c, 220);
    if (p2) fx_pad2(fx, 0x3c8cff, 220);
  } else {
    if (ev & PUCK_EV_HIT1) fx_pad(fx, 0xeb3c3c, 35);
    if ((ev & PUCK_EV_HIT2) && p2) fx_pad2(fx, 0x3c8cff, 35);
  }
}

static void hidden_tick(app_t* app, uint32_t now) {
  (void)now;
  if (puck_running(&app->puck)) {
    puck_pause(&app->puck);
    LOG_I(TAG, "paused: another screen took over (%d-%d)", app->puck.score[0], app->puck.score[1]);
  }
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  pad_kind_t k = app_pad_kind(app);
  puck_render(&app->puck, fb, now, k, app_face_layout(app, k));
}

const app_def_t APP_PUCK = {
    .view = VIEW_PUCK,
    .menu = MENU_APP_PUCK,
    .view_name = "hockey",
    .row_id = "hockey",
    .row = row,
    .open = open,
    .press = press,
    .tick = tick,
    .hidden_tick = hidden_tick,
    .render = render,
    .press2 = press2,
};
