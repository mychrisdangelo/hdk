// SCREENSAVER on the PS menu (the scenes: core/screensaver.c). Cycles soothing / trippy animations.
// ✕ or → next scene · ← previous · △ hold this scene (again: cycle) · ○ back to the menu.
// A Claude prompt still takes the screen as usual; the "!" shows while one waits.
#include <stdio.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.saver";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  (void)app;
  *g = GLYPH_SPARK;
  *c = rgb(180, 120, 255);
  snprintf(label, n, "SCREENSAVER");
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)fx;
  saver_reset(&app->saver, app->saver.seed * 1103515245u + 12345u + now, now);
  app->view = VIEW_SAVER;
  LOG_I(TAG, "menu → screensaver (%s)", saver_scene_name(app->saver.scene));
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)fx;
  switch (b) {
    case BTN_CIRCLE:
      LOG_I(TAG, "screensaver → menu");
      menu_open(app);
      break;
    case BTN_CROSS:
    case BTN_RIGHT:
    case BTN_DOWN: saver_next(&app->saver, +1, now); break;
    case BTN_LEFT:
    case BTN_UP: saver_next(&app->saver, -1, now); break;
    case BTN_TRIANGLE: saver_toggle_hold(&app->saver, now); break;
    default: break;
  }
}

static void tick(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)fx;
  saver_tick(&app->saver, now);
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  saver_render(&app->saver, fb, now, app_pending_count(app) > 0);
}

const app_def_t APP_SAVER = {
    .view = VIEW_SAVER,
    .menu = MENU_APP_SAVER,
    .view_name = "screensaver",
    .row_id = "screensaver",
    .row = row,
    .open = open,
    .press = press,
    .tick = tick,
    .render = render,
};
