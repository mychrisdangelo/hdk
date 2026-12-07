// Things drawn over (or instead of) whatever app is on screen:
//   CONNECT <COMPUTER>?   a computer asked to connect (core/pairing.c): on top of everything until ✕ / ○ / timeout
//   PAIR? countdown       the power-on pairing window (VIEW_BOOT), only on a Tidbyt that never paired
//   hint                  a short tip over the home screen's footer
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "core/app_internal.h"
#include "core/log.h"
#include "core/pairing.h"
#include "core/ui/widgets.h"
#include "core/util.h"

static const char* TAG = "overlay";

// ---------------------------------------------------------------- hint

void app_set_hint(app_t* app, const char* text, uint32_t now) {
  str_copy(app->hint, sizeof(app->hint), text);
  app->hint_until = now + 2500;
  LOG_I(TAG, "hint: %s", text);
}

void overlay_render_hint(const app_t* app, fb_t* fb, uint32_t now) {
  if (app->hint[0] && (int32_t)(app->hint_until - now) > 0) {  // wrap-safe; a short tip over the footer
    fb_rect(fb, 0, 22, 64, 10, rgb(20, 20, 30));
    text_ticker(fb, 0, 24, 64, app->hint, C_YELLOW, now);
  }
}

// ---------------------------------------------------------------- power-on pairing window

void app_boot_window(app_t* app, uint32_t now, uint32_t ms, bool show) {
  if (show) app->view = VIEW_BOOT;
  app->boot_until = (now + ms) | 1;  // 0 = no window
  app->boot_window_ms = ms ? ms : 1;
  LOG_I(TAG, "power-on pairing window: %ums, %s", (unsigned)ms,
        show ? "PAIR? countdown (never paired)" : "searching quietly (paired controllers reconnect with PS)");
}

bool app_boot_searching(const app_t* app, uint32_t now) {
  return app->boot_until && !app_time_reached(now, app->boot_until) && !app->pad.connected;
}

// Power-on: a window to pair a controller (restarting it is "pair"; the back button also opens pairing).
void boot_render(const app_t* app, fb_t* fb, uint32_t now) {
  int left = (int)((int32_t)(app->boot_until - now) + 999) / 1000;
  if (left < 0) left = 0;
  if (left > (int)(app->boot_window_ms / 1000)) left = (int)(app->boot_window_ms / 1000);
  fb_rect(fb, 0, 0, 64, 7, rgb(60, 20, 55));
  glyph_draw(fb, 1, 1, GLYPH_PAD, C_PINK);
  text_draw(fb, 9, 1, "PAIR?", C_WHITE);
  char n[8];
  snprintf(n, sizeof(n), "%d", left);
  text_draw(fb, 63 - text_width(n), 1, n, C_YELLOW);
  char how[128];  // no controller to hand? the web page's Remote drives everything
  if (app->net_ip[0])
    snprintf(how, sizeof(how), "DUALSENSE: HOLD PS + CREATE   SWITCH PRO / JOY-CON: HOLD SYNC   NO CONTROLLER? OPEN HTTP://%s",
             app->net_ip);
  else snprintf(how, sizeof(how), "DUALSENSE: HOLD PS + CREATE   SWITCH PRO / JOY-CON: HOLD SYNC");
  text_ticker(fb, 0, 9, 64, how, C_WHITE, now);
  char press[24];
  snprintf(press, sizeof(press), "OR PRESS %s", ui_role_name(app, BTN_PS));
  text_draw(fb, 0, 17, press, C_DIM);
  // shrinking bar = time left
  int w = (int)((int64_t)(int32_t)(app->boot_until - now) * 64 / (app->boot_window_ms ? app->boot_window_ms : 1));
  if (w < 0) w = 0;
  if (w > 64) w = 64;
  fb_rect(fb, 0, 26, 64, 3, rgb(30, 15, 30));
  fb_rect(fb, 0, 26, w, 3, C_PINK);
}

// ---------------------------------------------------------------- dispatch

bool overlay_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx) {
  if (reset_press(app, b, now, fx)) return true;  // the back button's screens answer first
  if (!pair_waiting(app)) return false;
  pair_press(app, b, now, fx);  // CONNECT <computer>? is on top of everything: ✕ yes, ○ no
  return true;
}

void overlay_tick(app_t* app, uint32_t now) {
  reset_tick(app, now);
  pair_tick(app, now);
  if (app->hint[0] && app_time_reached(now, app->hint_until)) {  // expired: drop it, so it can't come back at wrap
    LOG_I(TAG, "hint expired: %s", app->hint);
    app->hint[0] = 0;
  }
  if (app->boot_until && (app_time_reached(now, app->boot_until) || app->pad.connected)) {
    LOG_I(TAG, "pairing window over (%s)", app->pad.connected ? "controller connected" : "time up");
    app->boot_until = 0;
    if (app->view == VIEW_BOOT) app->view = VIEW_HOME;
  }
}

// CONNECT <COMPUTER>?  (header: TIDBYT 2374 when the unit is known) A computer asked to use this Tidbyt; the code matches the one it shows. ✕ yes · ○ no.
static void view_connect(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(20, 50, 90));
  // With a known unit the header names THIS Tidbyt (two on one network: you see which one is asking).
  text_draw(fb, 1, 1, app->unit_id[0] ? app->unit_name : "CONNECT?", C_WHITE);
  int left = (int)((int32_t)(app->pair.deadline - now) + 999) / 1000;
  if (left < 0) left = 0;
  if (left > (int)(APP_PAIR_TTL_MS / 1000)) left = (int)(APP_PAIR_TTL_MS / 1000);
  char n[8];
  snprintf(n, sizeof(n), "%d", left);
  text_draw(fb, 63 - text_width(n), 1, n, C_DIM);
  char name[40];
  if (app->unit_id[0]) snprintf(name, sizeof(name), "CONNECT %s?", app->pair.name);
  else snprintf(name, sizeof(name), "%s", app->pair.name);
  for (char* c = name; *c; c++) *c = (char)toupper((unsigned char)*c);
  text_ticker(fb, 0, 9, 64, name, C_WHITE, now);
  text_draw(fb, 0, 17, "CODE", C_DIM);
  // pinned (over HTTPS): "----" until the computer reveals its nonce (✕ waits for it), then the code bound to this
  // Tidbyt's key, marked TLS
  text_draw(fb, 22, 17, app->pair.code[0] ? app->pair.code : "----", app->pair.code[0] ? C_YELLOW : C_DIM);
  if (app->pair.pinned) text_draw(fb, 64 - text_width("TLS"), 17, "TLS", C_GREEN);
  glyph_draw(fb, 2, 25, GLYPH_CROSS, C_BLUE);
  text_draw(fb, 8, 25, "YES", C_GREEN);
  glyph_draw(fb, 34, 25, GLYPH_CIRCLE, C_RED);
  text_draw(fb, 40, 25, "NO", C_DIM);
}

bool overlay_render(const app_t* app, fb_t* fb, uint32_t now) {
  if (reset_render(app, fb, now)) return true;
  if (app->pair.state != PAIR_WAITING) return false;
  view_connect(app, fb, now);
  return true;
}
