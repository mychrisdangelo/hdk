// WISP on the PS menu (the game itself: core/wisp.c). ○ = back to the menu, the run pauses; OPTIONS pauses too;
// opening it again resumes where you left it (after a crash it starts on the title screen).
#include <stdio.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.wisp";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_SPARK;
  *c = rgb(235, 245, 255);  // the spark's near-white (LANDER is cyan, DUSTRUN orange)
  snprintf(label, n, app->wisp.state == WISP_PAUSED ? "WISP (PAUSED %d)" : "WISP", app->wisp.score);
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)fx;
  wisp_t* g = &app->wisp;
  if (!g->gen_col || g->state == WISP_OVER) wisp_reset(g, g->rng ^ 0x77157a11u ^ now);
  app->view = VIEW_WISP;
  LOG_I(TAG, "menu → wisp (%s, score %d, best %d)", g->state == WISP_PAUSED ? "paused" : "title", g->score, g->best);
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)fx;
  if (b == BTN_CIRCLE) {  // ○ = back to the menu; the run pauses
    wisp_pause(&app->wisp);
    LOG_I(TAG, "wisp → menu (score %d)", app->wisp.score);
    menu_open(app);
  } else {
    wisp_press(&app->wisp, b, now);
  }
}

static void tick(app_t* app, uint32_t now, fx_list_t* fx) {
  // Hold to rise: held roles (through the face layout) and the analog R2. Keyboard / API presses pulse (0, 0).
  uint32_t held = 0;
  int r2 = 0;
  if (app->pad.connected) {
    pad_kind_t k = app_pad_kind(app);
    held = padmap_to_roles(k, app_face_layout(app, k), app->pad.buttons);
    r2 = app->pad.r2;
  }
  wisp_set_held(&app->wisp, held, r2, now);
  int ev = wisp_tick(&app->wisp, now);
  if (ev & WISP_EV_CRASH) fx_pad(fx, 0xff2030, 400);       // the rock: a long buzz
  else if (ev & WISP_EV_MOTE) fx_pad(fx, 0xffd050, 60);    // a mote: a tick
  else if (ev & WISP_EV_START) fx_pad(fx, app->lightbar, 80);
}

// A prompt or PS took the screen mid-run: it pauses.
static void hidden_tick(app_t* app, uint32_t now) {
  (void)now;
  if (!wisp_running(&app->wisp)) return;
  wisp_pause(&app->wisp);
  LOG_I(TAG, "wisp paused: left the screen (%s)", app_view_name(app->view));
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  pad_kind_t k = app_pad_kind(app);
  wisp_render(&app->wisp, fb, now, app_pending_count(app) > 0,
              (wisp_labels_t){.kind = k, .layout = app_face_layout(app, k)});
}

const app_def_t APP_WISP = {
    .view = VIEW_WISP,
    .menu = MENU_APP_WISP,
    .view_name = "wisp",
    .row_id = "wisp",
    .row = row,
    .open = open,
    .press = press,
    .tick = tick,
    .hidden_tick = hidden_tick,
    .render = render,
};
