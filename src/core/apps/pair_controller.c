// PAIR CONTROLLER: the Bluetooth search is on only while this app is on screen (the radio is shared with WiFi;
// the shell's sync_net() applies the rule). However it is left (○, PS, Create, a prompt opening, reset) the leave
// hook turns the search off. △ then △ forgets every controller.
#include <stdio.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.pair";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  (void)app;
  *g = GLYPH_PAD;
  *c = C_PINK;
  snprintf(label, n, "PAIR CONTROLLER");
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  app->view = VIEW_PAIR;
  app->pair_since = now;
  app->forget_armed = false;
  fx_bt_pair(fx, true);
  LOG_I(TAG, "menu → pair controller: searching");
}

static void leave(app_t* app, fx_list_t* fx) {
  fx_bt_pair(fx, false);
  LOG_I(TAG, "pair controller closed (now %s): search off", app->view == VIEW_HOME ? "home" : "elsewhere");
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  if (b == BTN_TRIANGLE && !app->forget_armed) {
    app->forget_armed = true;
    LOG_I(TAG, "pair controller: forget-all armed (△ again to confirm)");
  } else if (b == BTN_TRIANGLE) {
    app->forget_armed = false;
    app->forgot_at = now;
    fx_bt_forget(fx);
    LOG_I(TAG, "pair controller: FORGET ALL controllers");
  } else if (app->forget_armed && b != BTN_CIRCLE) {
    app->forget_armed = false;  // any other button cancels
    LOG_I(TAG, "pair controller: forget-all cancelled");
  } else if (b == BTN_CIRCLE) {  // ○ = done (the leave hook turns the search off, like every other way out)
    LOG_I(TAG, "pair controller: done");
    menu_open(app);
  }
}

// How to put each kind of controller into pairing mode: one controller per page, each page one full ticker lap,
// starting with the kind you used last (so a Switch household sees Switch first).
typedef struct {
  pad_kind_t kind;
  const char* text;
  rgb_t color;
} how_to_t;
static const how_to_t HOW_TO[] = {
    {PAD_KIND_DUALSENSE, "DUALSENSE: HOLD PS + CREATE TILL THE LIGHT FLASHES", {90, 160, 255}},
    {PAD_KIND_JOYCON, "JOY-CON: HOLD THE SMALL SYNC BUTTON ON THE RAIL TILL THE LIGHTS RUN", {255, 80, 70}},
    {PAD_KIND_SWITCH_PRO, "SWITCH PRO: HOLD THE SMALL SYNC BUTTON NEXT TO USB-C", {255, 80, 70}},
};
#define N_HOW_TO ((int)(sizeof(HOW_TO) / sizeof(HOW_TO[0])))

static uint32_t page_ms(const char* t) { return TICKER_PAUSE_MS + (uint32_t)(text_width(t) + TICKER_GAP) * TICKER_STEP_MS; }

static int pair_how_to_page(const app_t* app, uint32_t now, uint32_t* local) {
  pad_kind_t k = app_pad_kind(app);
  int first = 0;
  for (int i = 0; i < N_HOW_TO; i++)
    if (HOW_TO[i].kind == k) first = i;
  uint32_t total = 0;
  for (int i = 0; i < N_HOW_TO; i++) total += page_ms(HOW_TO[i].text);
  uint32_t t = (now - app->pair_since) % total;
  for (int n = 0; n < N_HOW_TO; n++) {
    int i = (first + n) % N_HOW_TO;
    uint32_t d = page_ms(HOW_TO[i].text);
    if (t < d) {
      *local = t;
      return i;
    }
    t -= d;
  }
  *local = 0;
  return first;
}

static void pair_how_to(const app_t* app, fb_t* fb, int y, uint32_t now) {
  uint32_t local;
  int i = pair_how_to_page(app, now, &local);
  // one lap per page, no wrap-around copy: the text scrolls out, then the next controller's text starts
  int off = text_ticker_offset(text_width(HOW_TO[i].text), local);
  text_draw_clip(fb, -off, y, HOW_TO[i].text, HOW_TO[i].color, 0, 64);
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(60, 20, 55));
  glyph_draw(fb, 1, 1, GLYPH_PAD, C_PINK);
  text_draw(fb, 9, 1, "PAIRING", C_WHITE);
  if ((now / 500) % 2) fb_rect(fb, 46, 2, 2, 2, C_PINK);  // searching blink
  pair_how_to(app, fb, 9, now);
  if (app->forget_armed) {
    fb_rect(fb, 0, 15, 64, 9, rgb(70, 10, 20));
    char again[48];
    snprintf(again, sizeof(again), "FORGET ALL CONTROLLERS? %s AGAIN", ui_role_name(app, BTN_TRIANGLE));
    text_ticker(fb, 0, 17, 64, again, C_WHITE, now);
  } else if (app->forgot_at && now - app->forgot_at < 4000) {
    text_ticker(fb, 0, 17, 64, "ALL CONTROLLERS FORGOTTEN", C_YELLOW, now);
  } else if (app->pad_name[0]) {
    char line[48];
    snprintf(line, sizeof(line), "ON: %s", app->pad_name);
    text_ticker(fb, 0, 17, 64, line, C_GREEN, now);
  } else {
    text_draw(fb, 0, 17, "SEARCHING...", C_DIM);
  }
  ui_role_btn(app, fb, 0, 25, BTN_CIRCLE, C_RED);
  text_draw(fb, 7, 25, "DONE", C_FAINT);
  ui_role_btn(app, fb, 30, 25, BTN_TRIANGLE, C_GREEN);
  text_draw(fb, 37, 25, "FORGET", C_FAINT);
}

const app_def_t APP_PAIR_CONTROLLER = {
    .view = VIEW_PAIR,
    .menu = MENU_APP_PAIR,
    .view_name = "pair",
    .row_id = "pair",
    .row = row,
    .open = open,
    .leave = leave,
    .press = press,
    .render = render,
};
