// CONTROLLER TEST: every button, stick and trigger live. Every button (○ too) is just being tested: only PS (or
// Create, a shortcut handled in app.c) leaves.
#include <stdio.h>
#include <string.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/view_diag_pad.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.padtest";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  (void)app;
  *g = GLYPH_PAD;
  *c = C_BLUE;
  snprintf(label, n, "CONTROLLER TEST");
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)now;
  (void)fx;
  app->view = VIEW_DIAG;
  LOG_I(TAG, "menu → controller test");
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  diag_status_t st = {.wifi_up = !strcmp(app->net_state, "up"), .http_active = false, .report_hz = app->pad_hz};
  view_diag_pad(fb, &app->pad, &st, now);
}

const app_def_t APP_CONTROLLER_TEST = {
    .view = VIEW_DIAG,
    .menu = MENU_APP_CONTROLLER,
    .view_name = "diag",
    .row_id = "controller_test",
    .row = row,
    .open = open,
    .render = render,
};
