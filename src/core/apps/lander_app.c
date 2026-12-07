// LANDER on the PS menu (the game itself: core/lander.c). ○ = back to the menu, the game pauses; OPTIONS pauses
// too; opening it again resumes where you left it.
#include <stdio.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.lander";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_SPARK;
  *c = rgb(80, 220, 255);
  snprintf(label, n, app->lander.state == LANDER_PAUSED ? "LANDER (PAUSED %d)" : "LANDER", app->lander.score);
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)fx;
  lander_t* g = &app->lander;
  if (!g->level || (g->state == LANDER_CRASHED && g->ships <= 0)) lander_reset(g, g->rng ^ 0x1a2d3e5u ^ now);
  else if (g->state == LANDER_PLAYING) g->state = LANDER_PAUSED;  // resume where you left it (OPTIONS goes on)
  app->view = VIEW_LANDER;
  LOG_I(TAG, "menu → lander (level %d, score %d, %s)", g->level, g->score, g->state == LANDER_PAUSED ? "paused" : "ready");
}

static void pause_game(app_t* app) {
  if (app->lander.state != LANDER_PLAYING) return;
  app->lander.state = LANDER_PAUSED;
  app->lander.thrusting = false;
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)fx;
  if (b == BTN_CIRCLE) {  // ○ = back to the menu; the game pauses
    pause_game(app);
    LOG_I(TAG, "lander → menu (level %d, score %d)", app->lander.level, app->lander.score);
    menu_open(app);
  } else {
    lander_press(&app->lander, b, now);
  }
}

static void tick(app_t* app, uint32_t now, fx_list_t* fx) {
  // Hold to burn: a real controller reports what is held (roles, through its face layout) + the left stick.
  // Keyboard / API presses carry no release, so the game pulses them instead (held 0).
  uint32_t held = 0;
  int stick = 0;
  if (app->pad.connected) {
    pad_kind_t k = app_pad_kind(app);
    held = padmap_to_roles(k, app_face_layout(app, k), app->pad.buttons);
    stick = app->pad.lx < -PAD_AXIS_MAX / 2 ? -1 : app->pad.lx > PAD_AXIS_MAX / 2 ? 1 : 0;
  }
  lander_set_held(&app->lander, held, stick, now);
  int ev = lander_tick(&app->lander, now);
  if (ev & LANDER_EV_CRASHED) fx_pad(fx, 0xff2030, 350);         // crash: a thud
  else if (ev & LANDER_EV_LANDED) fx_pad(fx, 0x3ddc84, 140);     // landed: a soft bump
  else if (ev & LANDER_EV_THRUST) fx_pad(fx, app->lightbar, 25); // engine lights: a tick
}

// A prompt or PS took the screen mid-game: the game pauses (the menu row says PAUSED; nothing runs unseen).
static void hidden_tick(app_t* app, uint32_t now) {
  (void)now;
  if (app->lander.state != LANDER_PLAYING) return;
  pause_game(app);
  LOG_I(TAG, "lander paused: left the screen (%s)", app_view_name(app->view));
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  pad_kind_t k = app_pad_kind(app);
  lander_render(&app->lander, fb, now, app_pending_count(app) > 0,
                (lander_labels_t){.kind = k, .layout = app_face_layout(app, k)});
}

const app_def_t APP_LANDER = {
    .view = VIEW_LANDER,
    .menu = MENU_APP_LANDER,
    .view_name = "lander",
    .row_id = "lander",
    .row = row,
    .open = open,
    .press = press,
    .tick = tick,
    .hidden_tick = hidden_tick,
    .render = render,
};
