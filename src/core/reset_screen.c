// The back button's screens and actions (decisions: core/back_button.c). Drawn on top of everything, like
// CONNECT <computer>?, because they answer something you just did with your hands on the Tidbyt.
//   HOLD       while the button is held (GPIO): what letting go does now, what holding longer does
//   FORGOT     CONTROLLERS FORGOTTEN, over the pairing screen (3 s)
//   CONFIRM    RESET EVERYTHING? — yes = press the back button again (works with no controller, and as a restart
//              on EN wiring) or the controller's yes; any other button or 15 s = no
//   RESETTING  until the device restarts into the wipe
//   DONE       after the wipe: what was forgotten (6 s)
#include <stdio.h>

#include "core/app.h"
#include "core/app_internal.h"
#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"

static const char* TAG = "reset";

#define RST_FORGOT_MS 3000u
#define RST_DONE_MS 6000u
#define RST_HOLD_SHOW_MS 600u  // a quick press never flashes the hold screen

static void show(app_t* app, rst_screen_t s, uint32_t now, uint32_t ms) {
  app->rst.screen = (uint8_t)s;
  app->rst.until = (now + ms) | 1;
}

static void open_pairing(app_t* app, uint32_t now, fx_list_t* fx) {
  if (app->view == VIEW_PAIR) return;
  const view_t was = app->view;
  APP_PAIR_CONTROLLER.open(app, now, fx);
  app_view_left(app, was, fx);
}

void app_back_button(app_t* app, rb_action_t a, uint32_t now, fx_list_t* fx) {
  app->now_ms = now;
  LOG_I(TAG, "back button: %s (view %s)", rb_action_name(a), app_view_name(app->view));
  switch (a) {
    case RB_NONE: return;
    case RB_PAIR:
      if (app->rst.screen == RST_SCREEN_HOLD) app->rst.screen = RST_SCREEN_NONE;
      open_pairing(app, now, fx);
      break;
    case RB_FORGET_CONTROLLERS:
      fx_bt_forget(fx);
      app->forgot_at = now;
      open_pairing(app, now, fx);
      show(app, RST_SCREEN_FORGOT, now, RST_FORGOT_MS);
      LOG_I(TAG, "every controller forgotten; pairing open");
      break;
    case RB_CONFIRM_ALL:
      show(app, RST_SCREEN_CONFIRM, now, RB_CONFIRM_MS);
      fx_pad(fx, 0xff2020, 300);
      LOG_W(TAG, "RESET EVERYTHING? asked (%us; back button again or %s = yes)", (unsigned)(RB_CONFIRM_MS / 1000),
            ui_role_name(app, BTN_CROSS));
      break;
    case RB_RESET_ALL:
      show(app, RST_SCREEN_RESETTING, now, 60000);
      fx_reset_all(fx);
      LOG_W(TAG, "RESET EVERYTHING confirmed: WiFi, computers, controllers (colour order kept)");
      break;
  }
}

void app_back_button_sample(app_t* app, bool pressed, uint32_t now, fx_list_t* fx) {
  if (!app->rst.gpio_ready) {
    rb_gpio_init(&app->rst.gpio, now);
    app->rst.gpio_ready = true;
  }
  rb_action_t a = rb_gpio_sample(&app->rst.gpio, pressed, now, app_reset_confirming(app, now));
  uint32_t held = rb_gpio_held_ms(&app->rst.gpio, now);
  if (held >= RST_HOLD_SHOW_MS && app->rst.screen != RST_SCREEN_RESETTING) {
    if (app->rst.screen != RST_SCREEN_HOLD) LOG_I(TAG, "back button held: showing what letting go does");
    show(app, RST_SCREEN_HOLD, now, 1000);  // renewed while held
  } else if (!held && app->rst.screen == RST_SCREEN_HOLD) {
    app->rst.screen = RST_SCREEN_NONE;
  }
  if (a != RB_NONE) app_back_button(app, a, now, fx);
}

void app_reset_done(app_t* app, uint32_t now) {
  show(app, RST_SCREEN_DONE, now, RST_DONE_MS);
  LOG_I(TAG, "showing RESET DONE");
}

bool app_reset_confirming(const app_t* app, uint32_t now) {
  return app->rst.screen == RST_SCREEN_CONFIRM && !app_time_reached(now, app->rst.until);
}

void reset_tick(app_t* app, uint32_t now) {
  if (!app->rst.screen || !app_time_reached(now, app->rst.until)) return;
  if (app->rst.screen == RST_SCREEN_CONFIRM) LOG_I(TAG, "RESET EVERYTHING? timed out: nothing changed");
  app->rst.screen = RST_SCREEN_NONE;
}

bool reset_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx) {
  switch ((rst_screen_t)app->rst.screen) {
    case RST_SCREEN_CONFIRM:
      if (b == BTN_CROSS) {
        app_back_button(app, RB_RESET_ALL, now, fx);
      } else {
        app->rst.screen = RST_SCREEN_NONE;
        LOG_I(TAG, "RESET EVERYTHING? answered no (button 0x%05x): nothing changed", (unsigned)b);
      }
      return true;
    case RST_SCREEN_FORGOT:
    case RST_SCREEN_DONE:
      app->rst.screen = RST_SCREEN_NONE;  // dismissed; the press is used up (it was a "got it")
      return true;
    case RST_SCREEN_RESETTING: return true;
    default: return false;  // HOLD (button still down) / none: presses go on as usual
  }
}

static void header(fb_t* fb, const char* title, rgb_t bg, rgb_t fg) {
  fb_rect(fb, 0, 0, 64, 7, bg);
  text_draw(fb, 1, 1, title, fg);
}

static void bar(fb_t* fb, uint32_t part, uint32_t whole, rgb_t c) {
  int w = whole ? (int)((uint64_t)(part > whole ? whole : part) * 64 / whole) : 64;
  fb_rect(fb, 0, 27, 64, 2, C_FAINT);
  fb_rect(fb, 0, 27, w, 2, c);
}

static void render_hold(const app_t* app, fb_t* fb, uint32_t now) {
  uint32_t held = rb_gpio_held_ms(&app->rst.gpio, now);  // the bar shows progress to the next stage
  header(fb, "BACK BUTTON", rgb(40, 40, 60), C_WHITE);
  if (held < RB_HOLD_FORGET_MS) {
    text_ticker(fb, 0, 9, 64, "LET GO: PAIR A CONTROLLER", C_WHITE, now);
    text_ticker(fb, 0, 17, 64, "KEEP HOLDING: FORGET CONTROLLERS", C_DIM, now);
    bar(fb, held, RB_HOLD_FORGET_MS, C_AMBER);
  } else if (held < RB_HOLD_ALL_MS) {
    text_ticker(fb, 0, 9, 64, "LET GO: FORGET CONTROLLERS", C_AMBER, now);
    text_ticker(fb, 0, 17, 64, "KEEP HOLDING: RESET EVERYTHING", C_DIM, now);
    bar(fb, held - RB_HOLD_FORGET_MS, RB_HOLD_ALL_MS - RB_HOLD_FORGET_MS, C_RED);
  } else {
    text_ticker(fb, 0, 9, 64, "LET GO: RESET EVERYTHING?", C_RED, now);
    text_draw(fb, 0, 17, "IT ASKS FIRST", C_DIM);
    bar(fb, 1, 1, C_RED);
  }
}

static void render_confirm(const app_t* app, fb_t* fb, uint32_t now) {
  header(fb, "RESET ALL?", rgb(90, 20, 25), C_WHITE);
  int left = (int)((int32_t)(app->rst.until - now) + 999) / 1000;
  if (left < 0) left = 0;
  char n[8];
  snprintf(n, sizeof(n), "%d", left);
  text_draw(fb, 63 - text_width(n), 1, n, C_YELLOW);
  text_ticker(fb, 0, 9, 64, "FORGETS WIFI, COMPUTERS AND CONTROLLERS. COLOURS STAY.", C_WHITE, now);
  text_ticker(fb, 0, 17, 64, "YES: PRESS THE BACK BUTTON AGAIN", C_YELLOW, now);
  ui_role_btn(app, fb, 1, 25, BTN_CROSS, C_BLUE);
  text_draw(fb, 8, 25, "YES", C_RED);
  ui_role_btn(app, fb, 33, 25, BTN_CIRCLE, C_DIM);
  text_draw(fb, 40, 25, "NO", C_DIM);
}

bool reset_render(const app_t* app, fb_t* fb, uint32_t now) {
  if (!app->rst.screen || app_time_reached(now, app->rst.until)) return false;
  fb_clear(fb);
  switch ((rst_screen_t)app->rst.screen) {
    case RST_SCREEN_HOLD: render_hold(app, fb, now); break;
    case RST_SCREEN_FORGOT:
      header(fb, "BACK BUTTON", rgb(40, 40, 60), C_WHITE);
      text_ticker(fb, 0, 9, 64, "CONTROLLERS FORGOTTEN", C_AMBER, now);
      text_draw(fb, 0, 17, "PAIR ONE NOW", C_WHITE);
      bar(fb, app->rst.until - now, RST_FORGOT_MS, C_PINK);
      break;
    case RST_SCREEN_CONFIRM: render_confirm(app, fb, now); break;
    case RST_SCREEN_RESETTING:
      header(fb, "RESET ALL", rgb(90, 20, 25), C_WHITE);
      text_draw(fb, 0, 13, "RESETTING...", C_YELLOW);
      break;
    case RST_SCREEN_DONE:
      header(fb, "RESET DONE", rgb(20, 70, 40), C_WHITE);
      text_ticker(fb, 0, 9, 64, "WIFI, COMPUTERS AND CONTROLLERS FORGOTTEN", C_WHITE, now);
      text_draw(fb, 0, 17, "COLOURS KEPT", C_DIM);
      bar(fb, app->rst.until - now, RST_DONE_MS, C_GREEN);
      break;
    default: return false;
  }
  return true;
}
