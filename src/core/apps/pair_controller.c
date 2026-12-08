// PAIR CONTROLLER: the Bluetooth search is on only while this app is on screen (the radio is shared with WiFi;
// the shell's sync_net() applies the rule). However it is left (○, PS, Create, a prompt opening, reset) the leave
// hook turns the search off. △ then △ forgets every controller.
// The web page can start / stop it too (app_controller_pair*, POST /api/v1/controller/pair|stop): a web-started
// search closes itself when a controller connects or after APP_PAIR_WEB_MS, and the outcome stays for the page.
#include <stdio.h>
#include <string.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"
#include "core/util.h"

static const char* TAG = "app.pair";

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  (void)app;
  *g = GLYPH_PAD;
  *c = C_PINK;
  snprintf(label, n, "PAIR CONTROLLER");
}

static const char* const RESULT_IDS[] = {"idle", "connected", "timed_out", "stopped", "closed"};

static void set_result(app_t* app, pair_result_t r, uint32_t now) {
  app->pair_result = (uint8_t)r;
  app->pair_result_at = now;
  app->pair_outcome = true;
  LOG_I(TAG, "pairing outcome: %s%s%s", RESULT_IDS[r], r == PAIR_RES_CONNECTED ? " " : "",
        r == PAIR_RES_CONNECTED ? app->pair_result_name : "");
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  app->view = VIEW_PAIR;
  app->pair_since = now;
  app->forget_armed = false;
  app->pair_web_until = 0;  // a web start sets it after opening
  app->pair_close_at = 0;
  app->pair_outcome = false;
  app->pair_was_connected = app->pad.connected;
  fx_bt_pair(fx, true);
  LOG_I(TAG, "menu → pair controller: searching");
}

static void leave(app_t* app, fx_list_t* fx) {
  fx_bt_pair(fx, false);
  if (!app->pair_outcome) set_result(app, PAIR_RES_CLOSED, app->now_ms);  // ○, PS, a prompt, ...
  app->pair_web_until = 0;
  app->pair_close_at = 0;
  LOG_I(TAG, "pair controller closed (now %s): search off", app->view == VIEW_HOME ? "home" : "elsewhere");
}

// Leave the pairing screen for HOME from a tick or the web (no press, so app_on_press's leave call doesn't run).
static void close_to_home(app_t* app, fx_list_t* fx) {
  app->view = VIEW_HOME;
  app_view_left(app, VIEW_PAIR, fx);
}

static void tick(app_t* app, uint32_t now, fx_list_t* fx) {
  if (app->pad.connected && !app->pair_was_connected) {  // a controller (re)connected while we search
    str_copy(app->pair_result_name, sizeof(app->pair_result_name), app->pad_name);
    set_result(app, PAIR_RES_CONNECTED, now);
    if (app->pair_web_until) {
      app->pair_close_at = now + APP_PAIR_WEB_CLOSE_MS;
      if (!app->pair_close_at) app->pair_close_at = 1;
    }
  }
  app->pair_was_connected = app->pad.connected;
  if (app->pair_close_at && app_time_reached(now, app->pair_close_at)) {
    LOG_I(TAG, "web-started pairing: '%s' connected, closing the pairing screen", app->pair_result_name);
    char h[32];  // the hint holds 31: a long controller name is cut
    snprintf(h, sizeof(h), "PAIRED: %.23s", app->pair_result_name);
    for (char* c = h; *c; c++)
      if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32);
    close_to_home(app, fx);
    app_set_hint(app, h, now);
  } else if (app->pair_web_until && !app->pair_close_at && app_time_reached(now, app->pair_web_until)) {
    LOG_W(TAG, "web-started pairing: no controller in %u s, search off", (unsigned)(APP_PAIR_WEB_MS / 1000));
    set_result(app, PAIR_RES_TIMED_OUT, now);
    close_to_home(app, fx);
    app_set_hint(app, "PAIRING TIMED OUT", now);
  }
}

// ---------------------------------------------------------------- the web page's buttons

int app_controller_pair(app_t* app, bool forget, uint32_t now, fx_list_t* fx, const char** err) {
  app->now_ms = now;
  if (app_net_mode(app) == NET_MODE_SETUP) {  // Bluetooth is paused while the setup network is up
    LOG_W(TAG, "web: pairing refused: WiFi setup is on (Bluetooth paused)");
    *err = "WiFi setup is on (Bluetooth is paused during it): close WiFi setup first";
    return 409;
  }
  if (forget && app->forgot_at && !app_time_reached(now, app->forgot_at + APP_PAIR_FORGET_GUARD_MS)) {
    LOG_W(TAG, "web: forget refused: controllers were forgotten %u ms ago", (unsigned)(now - app->forgot_at));
    *err = "controllers were just forgotten: wait a few seconds";
    return 429;
  }
  const view_t was = app->view;
  if (was == VIEW_PAIR) {  // already searching: restart its clock (and the screen's how-to)
    app->pair_since = now;
    app->pair_outcome = false;
    app->pair_close_at = 0;
    app->forget_armed = false;
    fx_bt_pair(fx, true);
  } else {
    APP_PAIR_CONTROLLER.open(app, now, fx);
    app_view_left(app, was, fx);  // e.g. a game pauses, the WiFi keyboard wipes its password
  }
  if (forget) {
    app->forgot_at = now ? now : 1;
    app->pair_was_connected = false;  // the connected one drops; it (or another) connecting again counts
    fx_bt_forget(fx);
  }
  app->pair_web_until = now + APP_PAIR_WEB_MS;
  if (!app->pair_web_until) app->pair_web_until = 1;
  LOG_I(TAG, "web: pair controller%s (was %s): searching for %u s", forget ? " after FORGETTING all controllers" : "",
        app_view_name(was), (unsigned)(APP_PAIR_WEB_MS / 1000));
  return 200;
}

int app_controller_pair_stop(app_t* app, uint32_t now, fx_list_t* fx, const char** err) {
  app->now_ms = now;
  if (app->view != VIEW_PAIR) {
    LOG_I(TAG, "web: stop searching: not searching (%s)", app_view_name(app->view));
    *err = "not searching";
    return 409;
  }
  set_result(app, PAIR_RES_STOPPED, now);
  close_to_home(app, fx);
  LOG_I(TAG, "web: stop searching → home");
  return 200;
}

const char* app_pair_state_id(const app_t* app) {
  if (app->view == VIEW_PAIR)  // still on screen: "connected" once one connected during this search
    return app->pair_outcome && app->pair_result == PAIR_RES_CONNECTED ? "connected" : "searching";
  return app->pair_result < sizeof(RESULT_IDS) / sizeof(RESULT_IDS[0]) ? RESULT_IDS[app->pair_result] : "idle";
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

int app_pair_how_to_count(void) { return N_HOW_TO; }
const char* app_pair_how_to(int i, pad_kind_t* kind) {
  if (i < 0 || i >= N_HOW_TO) return NULL;
  if (kind) *kind = HOW_TO[i].kind;
  return HOW_TO[i].text;
}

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
  } else if (app->pair_web_until && !app_time_reached(now, app->pair_web_until)) {
    char line[24];  // started from the web page: it gives up by itself, so say when
    uint32_t left = (app->pair_web_until - now + 999) / 1000;
    snprintf(line, sizeof(line), "SEARCHING %u:%02u", (unsigned)(left / 60), (unsigned)(left % 60));
    text_draw(fb, 0, 17, line, C_DIM);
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
    .tick = tick,
    .render = render,
};
