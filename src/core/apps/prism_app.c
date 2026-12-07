// PRISM on the PS menu (the game itself: core/prism.c). ○ = back to the menu, the run pauses; OPTIONS pauses too;
// opening it again resumes where you left it (after game over it starts on the title screen).
#include <stdio.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.prism";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_TRIANGLE;
  *c = rgb(255, 225, 150);  // light through glass (LANDER is cyan, DUSTRUN orange, SCREENSAVER violet)
  if (app->prism.state == PRISM_PAUSED) snprintf(label, n, "PRISM (PAUSED %d)", app->prism.score);
  else snprintf(label, n, "PRISM");
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)fx;
  prism_t* g = &app->prism;
  if (!g->gen_col || g->state == PRISM_OVER) prism_reset(g, g->rng ^ 0x9715a3c1u ^ now);
  app->view = VIEW_PRISM;
  LOG_I(TAG, "menu → prism (%s, stage %d, score %d, best %d)", g->state == PRISM_PAUSED ? "paused" : "title",
        g->stage, g->score, g->best);
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)fx;
  if (b == BTN_CIRCLE) {  // ○ = back to the menu; the run pauses
    prism_pause(&app->prism);
    LOG_I(TAG, "prism → menu (score %d)", app->prism.score);
    menu_open(app);
  } else {
    prism_press(&app->prism, b, now);
  }
}

static void tick(app_t* app, uint32_t now, fx_list_t* fx) {
  // Hold to move / fire: held roles (the controller through its face layout, or the web Remote's press-and-hold)
  // and the left stick. Keyboard / single API presses pulse.
  uint32_t held = app_held_roles(app, now);  // the controller's + the web Remote's
  int lx = 0, ly = 0;
  if (app->pad.connected) {
    lx = app->pad.lx;
    ly = app->pad.ly;
  }
  prism_set_held(&app->prism, held, lx, ly, now);
  int ev = prism_tick(&app->prism, now);
  if (ev & PRISM_EV_OVER) fx_pad(fx, 0xff2030, 600);            // game over: a long buzz
  else if (ev & PRISM_EV_HURT) fx_pad(fx, 0xff4020, 300);       // hit
  else if (ev & PRISM_EV_CLEAR) fx_pad(fx, 0xc080ff, 400);      // guardian down
  else if (ev & PRISM_EV_FLARE) fx_pad(fx, 0xffffff, 250);
  else if (ev & PRISM_EV_SHARD) fx_pad(fx, 0x80ffb0, 60);       // a shard: a tick
  else if (ev & PRISM_EV_START) fx_pad(fx, app->lightbar, 80);
}

// A prompt or PS took the screen mid-run: it pauses.
static void hidden_tick(app_t* app, uint32_t now) {
  (void)now;
  if (!prism_running(&app->prism)) return;
  prism_pause(&app->prism);
  LOG_I(TAG, "prism paused: left the screen (%s)", app_view_name(app->view));
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  pad_kind_t k = app_pad_kind(app);
  prism_render(&app->prism, fb, now, app_pending_count(app) > 0,
               (prism_labels_t){.kind = k, .layout = app_face_layout(app, k)});
}

const app_def_t APP_PRISM = {
    .view = VIEW_PRISM,
    .menu = MENU_APP_PRISM,
    .view_name = "prism",
    .row_id = "prism",
    .row = row,
    .open = open,
    .press = press,
    .tick = tick,
    .hidden_tick = hidden_tick,
    .render = render,
};
