// SETTINGS on the PS menu: this unit's preferences (core/settings.h) + the colour order, one row each.
//   ↑/↓ choose a row · ←/→ change it (applied at once, saved: FX_SETTINGS / FX_DISPLAY) · ✕ = → (COLOURS: opens
//   the colour balance page) · ○ back to the menu.
// COLOUR BALANCE page: a white / grey test pattern on top (so two Tidbyts side by side can be matched), R G B
//   below. ↑/↓ choose a colour · ←/→ 5 % down/up · △ all back to 100 % · ○ or ✕ back to the list.
// Also here (it owns app->set and the idle fields): the idle rules — SCREENSAVER AFTER starts the screensaver
// by itself from HOME / the menu, SCREEN OFF AFTER blanks the panel; any press (controller or web remote), a
// prompt, a computer asking to connect or new Claude activity wakes it; a prompt always wins.
#include <stdio.h>
#include <string.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/pairing.h"
#include "core/ui/widgets.h"
#include "core/util.h"

static const char* TAG = "app.settings";

enum { ROW_BRIGHT, ROW_COLOURS, ROW_ORDER, ROW_SAVER, ROW_OFF, ROW_SPEED, ROW_RUMBLE, ROW_DEFAULTS, ROW_COUNT };
static const char* const ROW_NAMES[ROW_COUNT] = {"BRIGHT", "COLOURS", "ORDER", "SAVER", "SLEEP", "SPEED", "RUMBLE", "DEFAULTS"};
#define RESET_ARM_MS 6000u  // DEFAULTS: the second ✕ must come within this
static const char* const ROW_IDS[ROW_COUNT] = {"brightness", "colours", "colour_order", "saver_after", "off_after",
                                              "text_speed", "rumble", "defaults"};
static const char* const CH_NAMES[3] = {"RED", "GREEN", "BLUE"};
#define PREVIEW_MS 8000u  // the web page's colour sliders show the test pattern this long after each change

// ------------------------------------------------------------------ shared with the shell / router

void app_settings_loaded(app_t* app, const settings_t* s) {
  app->set = *s;
  if (settings_sanitize(&app->set)) LOG_W(TAG, "saved settings were out of range: fixed");
  char d[128];
  settings_describe(&app->set, d, sizeof(d));
  LOG_I(TAG, "settings loaded: %s", d);
}

uint16_t app_rumble_ms(const app_t* app, uint16_t ms) { return app->set.rumble ? ms : 0; }

void app_settings_changed(app_t* app, const char* what, fx_list_t* fx) {
  settings_sanitize(&app->set);
  char d[128];
  settings_describe(&app->set, d, sizeof(d));
  LOG_I(TAG, "setting %s changed → %s", what, d);
  fx_settings(fx, &app->set);
}

void app_settings_preview(app_t* app, uint32_t now) {
  app->setui.preview_until = (now + PREVIEW_MS) | 1;
  LOG_I(TAG, "colour test pattern on for %us (web page adjusting colours)", (unsigned)(PREVIEW_MS / 1000));
}

static bool previewing(const app_t* app, uint32_t now) {
  return app->setui.preview_until && !app_time_reached(now, app->setui.preview_until);
}

const char* app_screen_state(const app_t* app) {
  if (app_screen_dark(app)) return "dark";
  if (app->view == VIEW_SAVER) return app->saver_auto ? "saver" : "on";
  return "on";
}

// ------------------------------------------------------------------ idle: screensaver by itself, screen off

// The most recent sign of life: a press, any Claude session's hook, or boot. Wrap-safe (smallest age wins).
static uint32_t last_activity(const app_t* app, uint32_t now) {
  uint32_t best = app->boot_ms;
  if (app->last_input_ms && now - app->last_input_ms < now - best) best = app->last_input_ms;
  for (int i = 0; i < APP_MAX_SESSIONS; i++)
    if (app->sessions[i].used && now - app->sessions[i].updated_ms < now - best) best = app->sessions[i].updated_ms;
  return best;
}

static bool wants_attention(const app_t* app) {
  return app_pending_count(app) > 0 || app->view == VIEW_PROMPT || app->view == VIEW_NEXT || pair_waiting(app) ||
         app->rst.screen != 0;
}

bool app_screen_dark(const app_t* app) { return app->dark && !wants_attention(app); }

// Screens the panel may go dark on: never a prompt, WiFi setup / choosing a network, pairing, the power-on
// window or STOP? (each of those is waiting for you or has its own timer).
static bool may_go_dark(view_t v) {
  switch (v) {
    case VIEW_PROMPT:
    case VIEW_NEXT:
    case VIEW_SETUP:
    case VIEW_WIFI_PICK:
    case VIEW_WIFI_KEYS:
    case VIEW_PAIR:
    case VIEW_BOOT:
    case VIEW_STOP: return false;
    default: return true;
  }
}

static void wake(app_t* app, const char* why) {
  if (app->dark) LOG_I(TAG, "screen on (%s)", why);
  app->dark = false;
  if (app->saver_auto && app->view == VIEW_SAVER) {
    app->view = app->saver_from;
    LOG_I(TAG, "screensaver ends (%s): back to %s", why, app_view_name(app->view));
  }
  app->saver_auto = false;
}

bool app_idle_press(app_t* app, uint32_t now) {
  const bool asleep = app->dark || (app->saver_auto && app->view == VIEW_SAVER);
  app->last_input_ms = now;
  if (!asleep) return false;
  wake(app, "a press");  // this press only wakes: it never also chooses something you couldn't see
  return true;
}

void app_idle_tick(app_t* app, uint32_t now, fx_list_t* fx) {
  if (app->view != VIEW_SAVER) app->saver_auto = false;  // a prompt or PS took the screen: no longer "by itself"
  uint32_t act = last_activity(app, now);
  if (wants_attention(app)) {
    if (app->dark) wake(app, "something needs you");
    app->dark = false;
    return;
  }
  if ((app->dark || app->saver_auto) && (int32_t)(act - app->idle_mark) > 0) {  // Claude did something new
    wake(app, "Claude activity");
    return;
  }
  uint32_t idle = now - act, off = settings_off_ms(&app->set), saver = settings_saver_ms(&app->set);
  if (!app->dark && off && idle >= off && may_go_dark(app->view)) {
    app->dark = true;
    app->idle_mark = now;
    LOG_I(TAG, "screen off after %u min idle (any button wakes it; prompts always show)", (unsigned)(off / 60000));
    return;
  }
  if (!app->dark && !app->saver_auto && saver && idle >= saver && (app->view == VIEW_HOME || app->view == VIEW_MENU)) {
    view_t from = app->view;
    APP_SAVER.open(app, now, fx);
    app->saver_auto = true;
    app->saver_from = from;
    app->idle_mark = now;
    LOG_I(TAG, "screensaver by itself after %u min idle (from %s; any button returns)", (unsigned)(saver / 60000),
          app_view_name(from));
  }
}

// ------------------------------------------------------------------ the app

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  (void)app;
  *g = GLYPH_DOT;
  *c = C_CYAN;
  snprintf(label, n, "SETTINGS - BRIGHTNESS, COLOURS, SCREENSAVER");
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)now;
  (void)fx;
  app->view = VIEW_SETTINGS;
  app->setui.page = 0;
  if (app->setui.cursor >= ROW_COUNT) app->setui.cursor = 0;
  char d[128];
  settings_describe(&app->set, d, sizeof(d));
  LOG_I(TAG, "menu → settings (%s, colour order %s)", d, DISPLAY_ORDERS[app->display_order % DISPLAY_ORDER_COUNT]);
}

static void change_row(app_t* app, int r, int dir, bool wrap, fx_list_t* fx) {
  settings_t* s = &app->set;
  bool ch = false;
  switch (r) {
    case ROW_BRIGHT: ch = settings_step_brightness(s, dir); break;
    case ROW_ORDER: {
      int o = ((int)app->display_order + dir + DISPLAY_ORDER_COUNT) % DISPLAY_ORDER_COUNT;
      app->display_order = (uint8_t)o;
      LOG_I(TAG, "setting colour_order changed → %s", DISPLAY_ORDERS[o]);
      fx_display(fx, app->display_order);
      fx_pad(fx, app->lightbar, app_rumble_ms(app, 40));
      return;
    }
    case ROW_SAVER:
      ch = settings_step_saver(s, dir);
      if (!ch && wrap) s->saver_after = dir > 0 ? 0 : SET_SAVER_CHOICES - 1, ch = true;
      break;
    case ROW_OFF:
      ch = settings_step_off(s, dir);
      if (!ch && wrap) s->off_after = dir > 0 ? 0 : SET_OFF_CHOICES - 1, ch = true;
      break;
    case ROW_SPEED:
      ch = settings_step_speed(s, dir);
      if (!ch && wrap) s->text_speed = dir > 0 ? 0 : SET_SPEED_CHOICES - 1, ch = true;
      break;
    case ROW_RUMBLE:
      s->rumble = !s->rumble;
      ch = true;
      break;
    default: return;
  }
  if (!ch) {
    LOG_I(TAG, "setting %s already at its %s", ROW_IDS[r], dir > 0 ? "top" : "bottom");
    return;
  }
  app_settings_changed(app, ROW_IDS[r], fx);
  fx_pad(fx, app->lightbar, app_rumble_ms(app, 40));  // a tick (none when RUMBLE just went off)
}

static void press_balance(app_t* app, button_t b, fx_list_t* fx) {
  uint8_t* c = &app->setui.channel;
  switch (b) {
    case BTN_UP: *c = (uint8_t)((*c + 2) % 3); break;
    case BTN_DOWN: *c = (uint8_t)((*c + 1) % 3); break;
    case BTN_LEFT:
    case BTN_RIGHT:
      if (settings_step_gain(&app->set, *c, b == BTN_RIGHT ? 1 : -1)) {
        char what[16];
        snprintf(what, sizeof(what), "%s gain", CH_NAMES[*c]);
        app_settings_changed(app, what, fx);
      } else LOG_I(TAG, "%s gain already at %u%%", CH_NAMES[*c], (unsigned)app->set.gain[*c]);
      break;
    case BTN_TRIANGLE:
      app->set.gain[0] = app->set.gain[1] = app->set.gain[2] = SET_GAIN_MAX;
      app_settings_changed(app, "colour balance reset", fx);
      break;
    case BTN_CIRCLE:
    case BTN_CROSS:
      app->setui.page = 0;
      LOG_I(TAG, "colour balance → settings list (gains %u/%u/%u)", (unsigned)app->set.gain[0], (unsigned)app->set.gain[1],
            (unsigned)app->set.gain[2]);
      break;
    default: break;
  }
}

// Every preference back to its default (brightness, colour balance, timers, text speed, rumble). The colour order
// stays: it describes how this panel is wired, and a wrong one makes every colour wrong.
void app_settings_restore_defaults(app_t* app, fx_list_t* fx) {
  settings_defaults(&app->set);
  app->setui.reset_armed = 0;
  app_settings_changed(app, "defaults restored (colour order kept)", fx);
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  if (app->setui.page == 1) {
    press_balance(app, b, fx);
    return;
  }
  uint8_t* cur = &app->setui.cursor;
  if (app->setui.reset_armed && (b != BTN_CROSS || *cur != ROW_DEFAULTS || app_time_reached(now, app->setui.reset_armed))) {
    LOG_I(TAG, "restore defaults: not confirmed (%s)", app_time_reached(now, app->setui.reset_armed) ? "timed out" : "another button");
    app->setui.reset_armed = 0;
  }
  if (b == BTN_CROSS && *cur == ROW_DEFAULTS) {
    if (app->setui.reset_armed) {
      app_settings_restore_defaults(app, fx);
      fx_pad(fx, app->lightbar, app_rumble_ms(app, 60));
    } else {
      app->setui.reset_armed = (now + RESET_ARM_MS) | 1;
      LOG_I(TAG, "restore defaults: armed, press again within %us to confirm", (unsigned)(RESET_ARM_MS / 1000));
    }
    return;
  }
  switch (b) {
    case BTN_UP: *cur = (uint8_t)((*cur + ROW_COUNT - 1) % ROW_COUNT); break;
    case BTN_DOWN: *cur = (uint8_t)((*cur + 1) % ROW_COUNT); break;
    case BTN_LEFT:
    case BTN_RIGHT:
      if (*cur == ROW_COLOURS) {
        if (b == BTN_RIGHT) app->setui.page = 1;
        break;
      }
      change_row(app, *cur, b == BTN_RIGHT ? 1 : -1, false, fx);
      break;
    case BTN_CROSS:
      if (*cur == ROW_COLOURS) {
        app->setui.page = 1;
        app->setui.channel = 0;
        LOG_I(TAG, "settings → colour balance (test pattern)");
      } else change_row(app, *cur, 1, true, fx);  // ✕ steps forward and wraps (brightness stops at the top)
      break;
    case BTN_CIRCLE:
      LOG_I(TAG, "settings → menu");
      menu_open(app);
      break;
    default: break;
  }
}

// ------------------------------------------------------------------ drawing

static void value_text(const app_t* app, int r, char* out, size_t n) {
  const settings_t* s = &app->set;
  switch (r) {
    case ROW_COLOURS:
      if (s->gain[0] == SET_GAIN_MAX && s->gain[1] == SET_GAIN_MAX && s->gain[2] == SET_GAIN_MAX) snprintf(out, n, "AS IS");
      else snprintf(out, n, "SET");
      break;
    case ROW_ORDER: {
      const char* o = DISPLAY_ORDERS[app->display_order % DISPLAY_ORDER_COUNT];
      snprintf(out, n, "%c%c%c", o[0] - 32, o[1] - 32, o[2] - 32);
      break;
    }
    case ROW_SAVER:
    case ROW_OFF: {
      uint8_t m = r == ROW_SAVER ? settings_saver_minutes(s->saver_after) : settings_off_minutes(s->off_after);
      if (!m) snprintf(out, n, "NEVER");
      else if (m % 60 == 0) snprintf(out, n, "%uH", (unsigned)(m / 60));
      else snprintf(out, n, "%uM", (unsigned)m);
      break;
    }
    case ROW_SPEED: snprintf(out, n, "%s", settings_speed_name(s->text_speed)); break;
    case ROW_RUMBLE: snprintf(out, n, "%s", s->rumble ? "ON" : "OFF"); break;
    case ROW_DEFAULTS: snprintf(out, n, "%s", app->setui.reset_armed && !app_time_reached(app->now_ms, app->setui.reset_armed) ? "SURE?" : "RESET"); break;
    default: out[0] = 0; break;
  }
}

// The brightness as 8 cells, lit up to the setting (each cell a little brighter than the one before).
static void bright_bar(const app_t* app, fb_t* fb, int x, int y, bool sel) {
  for (int i = 0; i < SET_BRIGHT_STEPS; i++) {
    bool on = i <= app->set.brightness;
    int v = 90 + i * 20;
    rgb_t c = on ? (sel ? rgb((uint8_t)v, (uint8_t)v, (uint8_t)(v / 3)) : rgb_dim(C_WHITE, 45)) : C_FAINT;
    fb_rect(fb, x + i * 3, y + (on ? 0 : 2), 2, on ? 5 : 1, c);
  }
}

static void render_list(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 6, rgb(10, 40, 50));
  text_draw(fb, 1, 0, "SETTINGS", C_WHITE);
  ui_role_btn(app, fb, 58, 0, BTN_CIRCLE, C_RED);
  fb_rect(fb, 0, 6, 64, 1, C_RULE);
  const int rows = 3, n = ROW_COUNT, cur = app->setui.cursor;
  const int top = cur < 1 ? 0 : (cur > n - rows ? n - rows : cur - 1);
  for (int r = 0; r < rows; r++) {
    int i = top + r, y = 9 + r * 8;
    bool sel = i == cur;
    if (sel) fb_rect(fb, 0, y - 1, 64, 7, C_SELECT);
    text_draw(fb, 1, y, ROW_NAMES[i], sel ? C_WHITE : C_DIM);
    if (i == ROW_BRIGHT) {
      bright_bar(app, fb, 40, y, sel);
      continue;
    }
    char v[16];
    value_text(app, i, v, sizeof(v));
    int w = text_width(v);
    if (i == ROW_DEFAULTS && app->setui.reset_armed && !app_time_reached(now, app->setui.reset_armed)) {
      // armed: "SURE" + the confirm button itself (✕ on a DualSense, A on a Switch controller), blinking, so it's
      // obvious which button says yes
      text_draw(fb, 64 - 7 - text_width("SURE") - 1, y, "SURE", C_YELLOW);
      if ((now / 400) % 2 == 0) ui_role_btn(app, fb, 58, y, BTN_CROSS, C_YELLOW);
      continue;
    }
    if (i == ROW_COLOURS) {
      text_draw(fb, 64 - w - 5, y, v, sel ? C_YELLOW : C_DIM);
      text_draw(fb, 61, y, ">", sel ? C_YELLOW : C_FAINT);
    } else text_draw(fb, 64 - w, y, v, sel ? C_YELLOW : C_DIM);
  }
  if (top > 0) fb_rect(fb, 62, 7, 2, 1, C_DIM);         // more above
  if (top + rows < n) fb_rect(fb, 62, 31, 2, 1, C_DIM);  // more below
}

// The colour test pattern: full white, half grey, quarter grey, then a strip of the three primaries — what you
// compare between two Tidbyts side by side (the shell applies brightness + gains to it like everything else).
static void test_pattern(fb_t* fb, int h) {
  fb_rect(fb, 0, 0, 22, h, rgb(255, 255, 255));
  fb_rect(fb, 22, 0, 21, h, rgb(128, 128, 128));
  fb_rect(fb, 43, 0, 21, h, rgb(64, 64, 64));
}

static void render_balance(const app_t* app, fb_t* fb, int selected) {
  test_pattern(fb, 10);
  static const rgb_t CH[3] = {{255, 60, 60}, {60, 255, 60}, {80, 120, 255}};
  for (int c = 0; c < 3; c++) {
    int y = 12 + c * 7;
    bool sel = c == selected;
    if (sel) fb_rect(fb, 0, y - 1, 64, 7, C_SELECT);
    text_draw(fb, 1, y, c == 0 ? "R" : c == 1 ? "G" : "B", CH[c]);
    int len = (app->set.gain[c] - SET_GAIN_MIN) * 32 / (SET_GAIN_MAX - SET_GAIN_MIN);
    fb_rect(fb, 6, y + 2, 32, 1, C_FAINT);
    fb_rect(fb, 6, y + 1, len, 3, sel ? CH[c] : rgb_dim(CH[c], 45));
    char pct[8];
    snprintf(pct, sizeof(pct), "%u%%", (unsigned)app->set.gain[c]);
    text_draw(fb, 64 - text_width(pct), y, pct, sel ? C_WHITE : C_DIM);
  }
}

static void render(const app_t* app, fb_t* fb, uint32_t now) {
  if (app->setui.page == 1) render_balance(app, fb, app->setui.channel);
  else render_list(app, fb, now);
}

// The web page adjusting colours: the test pattern over whatever is on screen, with the gains (app.c draws it
// on top of every view except a prompt while previewing).
bool app_settings_render_preview(const app_t* app, fb_t* fb, uint32_t now) {
  if (!previewing(app, now) || app->view == VIEW_PROMPT || app->view == VIEW_NEXT) return false;
  render_balance(app, fb, -1);  // the balance page's look, nothing selected
  return true;
}

const app_def_t APP_SETTINGS = {
    .view = VIEW_SETTINGS,
    .menu = MENU_APP_SETTINGS,
    .view_name = "settings",
    .row_id = "settings",
    .row = row,
    .open = open,
    .press = press,
    .render = render,
};
