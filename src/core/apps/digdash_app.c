// DIGDASH on the PS menu (the game itself: core/digdash.c). Only PS / Home leaves (the run pauses; ○ / B is the
// shovel swipe in here); OPTIONS pauses too; opening it again resumes where you left it (after game over it starts on
// the title screen).
#include <stdio.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.digdash";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_DOT;
  *c = rgb(255, 200, 40);  // a gold coin
  if (app->digdash.state == DIGDASH_PAUSED) snprintf(label, n, "DIGDASH (PAUSED %d)", app->digdash.score);
  else snprintf(label, n, "DIGDASH");
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)fx;
  digdash_t* g = &app->digdash;
  if (!g->gen_col || g->state == DIGDASH_OVER) digdash_reset(g, g->rng ^ 0x5bd1e995u ^ now);
  app->view = VIEW_DIGDASH;
  LOG_I(TAG, "menu → digdash (%s, gold %d, best %d)", g->state == DIGDASH_PAUSED ? "paused" : "title", g->score,
        g->best);
}

// Buttons by POSITION, the classic platformer layout: the bottom face button swipes the shovel, the right one jumps —
// ✕ swipe / ○ jump on PlayStation, B swipe / A jump on Switch. Roles already follow the controller's layout
// (padmap), so on a confirm-right pad (Nintendo) right = BTN_CROSS and bottom = BTN_CIRCLE, which is what the game
// wants (BTN_CROSS = jump, BTN_CIRCLE = swipe); on a confirm-bottom pad (PlayStation) ✕ and ○ swap. Keyboard / web
// Remote with no controller: no swap (cross = jump, circle = swipe).
static bool swap_face(const app_t* app) {
  if (!app->pad.connected) return false;
  pad_kind_t k = app_pad_kind(app);
  return app_face_layout(app, k) == FACE_CONFIRM_BOTTOM;
}
static uint32_t to_game(const app_t* app, uint32_t roles) {
  if (!swap_face(app)) return roles;
  uint32_t r = roles & ~(uint32_t)(BTN_CROSS | BTN_CIRCLE);
  if (roles & BTN_CROSS) r |= BTN_CIRCLE;
  if (roles & BTN_CIRCLE) r |= BTN_CROSS;
  return r;
}

// Every button goes to the game: ○ / B is the swipe here, not "back". Only PS / Home leaves (app.c opens the menu
// and hidden_tick pauses the run).
static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)fx;
  button_t gb = (button_t)to_game(app, (uint32_t)b);
  if (gb != b) LOG_D(TAG, "button 0x%05x → game 0x%05x (by position)", (unsigned)b, (unsigned)gb);
  digdash_press(&app->digdash, gb, now);
}

static void tick(app_t* app, uint32_t now, fx_list_t* fx) {
  // Held roles (the controller through its face layout, or the web Remote's press-and-hold) + the left stick.
  uint32_t held = to_game(app, app_held_roles(app, now));
  int lx = app->pad.connected ? app->pad.lx : 0;
  digdash_set_held(&app->digdash, held, lx, now);
  int ev = digdash_tick(&app->digdash, now);
  if (ev & DIGDASH_EV_OVER) fx_pad(fx, 0xff2030, 600);         // game over: a long buzz
  else if (ev & DIGDASH_EV_HURT) fx_pad(fx, 0xff4020, 300);    // lost a heart
  else if (ev & DIGDASH_EV_BOUNCE) fx_pad(fx, 0xffc828, 45);   // every bounce: a short thump
  else if (ev & DIGDASH_EV_SWIPE) fx_pad(fx, 0xfff0c0, 60);    // the swipe connected
  else if (ev & DIGDASH_EV_START) fx_pad(fx, app->lightbar, 80);
}

// A prompt or PS took the screen mid-run: it pauses.
static void hidden_tick(app_t* app, uint32_t now) {
  (void)now;
  if (!digdash_running(&app->digdash)) return;
  digdash_pause(&app->digdash);
  LOG_I(TAG, "digdash paused: left the screen (%s)", app_view_name(app->view));
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  pad_kind_t k = app_pad_kind(app);
  bool swap = swap_face(app);
  digdash_render(&app->digdash, fb, now, app_pending_count(app) > 0,
                 (digdash_labels_t){.kind = k,
                                    .layout = app_face_layout(app, k),
                                    .jump_role = swap ? BTN_CIRCLE : BTN_CROSS,
                                    .swipe_role = swap ? BTN_CROSS : BTN_CIRCLE});
}

const app_def_t APP_DIGDASH = {
    .view = VIEW_DIGDASH,
    .menu = MENU_APP_DIGDASH,
    .view_name = "digdash",
    .row_id = "digdash",
    .row = row,
    .open = open,
    .press = press,
    .tick = tick,
    .hidden_tick = hidden_tick,
    .render = render,
};
