// DUSTRUN on the PS menu (the game itself: core/dustrun.c). ○ = back to the menu, the race pauses; OPTIONS
// pauses too; opening it again resumes where you left it (a finished / timed-out race starts over).
#include <stdio.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.dustrun";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_SPARK;
  *c = rgb(255, 150, 60);
  snprintf(label, n, app->dustrun.state == DUSTRUN_PAUSED ? "DUSTRUN (PAUSED L%d)" : "DUSTRUN", app->dustrun.lap);
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)fx;
  dustrun_t* g = &app->dustrun;
  if (!g->lap || g->state == DUSTRUN_FINISHED || g->state == DUSTRUN_TIMEUP) dustrun_reset(g, g->rng ^ 0x2d57c3a9u ^ now);
  else dustrun_pause(g);  // resume where you left it (OPTIONS / ✕ goes on)
  app->view = VIEW_DUSTRUN;
  LOG_I(TAG, "menu → dustrun (lap %d, %s)", g->lap, g->state == DUSTRUN_PAUSED ? "paused" : "title");
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)fx;
  if (b == BTN_CIRCLE) {  // ○ = back to the menu; the race pauses
    dustrun_pause(&app->dustrun);
    LOG_I(TAG, "dustrun → menu (lap %d)", app->dustrun.lap);
    menu_open(app);
  } else {
    dustrun_press(&app->dustrun, b, now);
  }
}

static void tick(app_t* app, uint32_t now, fx_list_t* fx) {
  // Hold to drive: held roles (through the face layout), the left stick and the analog triggers.
  // Keyboard / API presses carry no release, so the game pulses them instead (all 0).
  uint32_t held = 0;
  int stick = 0, r2 = 0, l2 = 0;
  if (app->pad.connected) {
    pad_kind_t k = app_pad_kind(app);
    held = padmap_to_roles(k, app_face_layout(app, k), app->pad.buttons);
    stick = app->pad.lx;
    r2 = app->pad.r2;
    l2 = app->pad.l2;
  }
  dustrun_set_held(&app->dustrun, held, stick, r2, l2, now);
  int ev = dustrun_tick(&app->dustrun, now);
  if (ev & (DUSTRUN_EV_CRASH | DUSTRUN_EV_SCENERY)) fx_pad(fx, 0xff2030, 300);       // a hit: a thud
  else if (ev & DUSTRUN_EV_TIMEUP) fx_pad(fx, 0xff2030, 450);                        // game over: a long buzz
  else if (ev & DUSTRUN_EV_FINISH) fx_pad(fx, 0x3ddc84, 400);                        // the flag
  else if (ev & (DUSTRUN_EV_CHECKPOINT | DUSTRUN_EV_LAP)) fx_pad(fx, 0x3ddc84, 120);  // more time
  else if (ev & DUSTRUN_EV_GO) fx_pad(fx, app->lightbar, 90);
  else if (ev & DUSTRUN_EV_LIGHT) fx_pad(fx, app->lightbar, 30);
  else if (ev & DUSTRUN_EV_SAND) fx_pad(fx, app->lightbar, 45);                      // the sand: a grumble
}

// A prompt or PS took the screen mid-race: the race pauses (the lights freeze too).
static void hidden_tick(app_t* app, uint32_t now) {
  (void)now;
  if (!dustrun_running(&app->dustrun)) return;
  dustrun_pause(&app->dustrun);
  LOG_I(TAG, "dustrun paused: left the screen (%s)", app_view_name(app->view));
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  pad_kind_t k = app_pad_kind(app);
  dustrun_render(&app->dustrun, fb, now, app_pending_count(app) > 0,
                 (dustrun_labels_t){.kind = k, .layout = app_face_layout(app, k)});
}

const app_def_t APP_DUSTRUN = {
    .view = VIEW_DUSTRUN,
    .menu = MENU_APP_DUSTRUN,
    .view_name = "dustrun",
    .row_id = "dustrun",
    .row = row,
    .open = open,
    .press = press,
    .tick = tick,
    .hidden_tick = hidden_tick,
    .render = render,
};
