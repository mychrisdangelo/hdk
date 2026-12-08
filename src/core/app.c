// The core's entry points (see core/core.h): init, presses, ticks, rendering. Each routes to the module that
// owns the state (core/app_internal.h has the map): overlays first, then the screen on top — the Claude app
// (home / prompt / STOP), the PS menu, or a menu app from the registry (apps/apps.h).
#include "core/app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/app_internal.h"
#include "core/apps/apps.h"
#include "core/log.h"
#include "core/pairing.h"
#include "core/util.h"

static const char* TAG = "app";

// ------------------------------------------------------------------ shared helpers

uint32_t app_status_color(sess_status_t s) {
  switch (s) {
    case SESS_IDLE: return 0x1440ff;
    case SESS_THINKING:
    case SESS_TOOL: return 0xff8a00;
    case SESS_NEEDS_YOU: return 0xff00a0;
    case SESS_DONE: return 0x00c83c;
  }
  return 0x101010;
}

void app_update_lightbar(app_t* app, fx_list_t* fx) {
  uint32_t c = 0x101030;
  if (app_pending_count(app)) c = app_status_color(SESS_NEEDS_YOU);
  else if (app->focus_session >= 0) c = app_status_color(app->sessions[app->focus_session].status);
  if (c != app->lightbar) {
    app->lightbar = c;
    fx_pad(fx, c, 0);
  }
}

void app_view_left(app_t* app, view_t was, fx_list_t* fx) {
  if (was == app->view) return;
  const app_def_t* a = apps_by_view(was);
  if (a && a->leave) a->leave(app, fx);
}

const char* app_view_name(view_t v) {
  switch (v) {
    case VIEW_HOME: return "home";
    case VIEW_PROMPT: return "prompt";
    case VIEW_MENU: return "menu";
    case VIEW_STOP: return "stop";
    case VIEW_NEXT: return "next";
    case VIEW_BOOT: return "boot";
    default: break;
  }
  const app_def_t* a = apps_by_view(v);
  return a ? a->view_name : "?";
}

// ------------------------------------------------------------------ entry points

void app_init(app_t* app, uint32_t now_ms) {
  memset(app, 0, sizeof(*app));
  app->focus_session = -1;
  app->focus_pending = -1;
  settings_defaults(&app->set);  // brightness as before, nothing idle, READ normal speed, rumble on
  app->focus_poll = -1;
  app->decide_timeout_ms = APP_DEFAULT_DECIDE_TIMEOUT_MS;
  app->boot_ms = now_ms;
  str_copy(app->transport, sizeof(app->transport), "sim");
  app->wifi_enabled = true;  // the device's default until the shell reports the saved setting
  str_copy(app->unit_name, sizeof(app->unit_name), "TIDBYT");
  for (int k = 0; k < PAD_KIND_COUNT; k++) app->face_layout[k] = (uint8_t)padmap_default_layout((pad_kind_t)k);
  LOG_I(TAG, "app init (max %d sessions, %d pending, %d menu apps)", APP_MAX_SESSIONS, APP_MAX_PENDING, apps_count());
  app->menu_sel_at = -1;
}

uint32_t app_held_roles(const app_t* app, uint32_t now) {
  uint32_t held = 0;
  if (app->pad.connected) {
    pad_kind_t k = app_pad_kind(app);
    held = padmap_to_roles(k, app_face_layout(app, k), app->pad.buttons);
  }
  if (app->remote_held && !app_time_reached(now, app->remote_until)) held |= app->remote_held;
  return held;
}

void app_on_pad_press(app_t* app, pad_kind_t kind, uint32_t raw, uint32_t raw_held, uint32_t now, fx_list_t* fx) {
  if ((unsigned)kind >= PAD_KIND_COUNT) kind = PAD_KIND_OTHER;
  face_layout_t layout = app_face_layout(app, kind);
  uint32_t b = padmap_to_roles(kind, layout, raw), held = padmap_to_roles(kind, layout, raw_held) | b;
  if (b != raw) LOG_I(TAG, "%s press 0x%05x → role 0x%05x (%s)", padmap_kind_id(kind), (unsigned)raw, (unsigned)b,
                      padmap_layout_name(kind, layout));
  // TODO(one controller per session): with several controllers, `kind` + a controller slot would pick the
  // session this press answers (planning.md). Today there is one controller and presses go to the app.
  for (uint32_t bit = 1; b; bit <<= 1)  // a role map is one bit → one bit, but stay safe if that ever changes
    if (b & bit) {
      b &= ~bit;
      app_on_press(app, (button_t)bit, held, now, fx);
    }
}

bool app_has_player2(const app_t* app) { return app->pad2.connected; }

uint32_t app_held2_roles(const app_t* app, uint32_t now) {
  uint32_t held = 0;
  if (app->pad2.connected) {
    pad_kind_t k = (pad_kind_t)(app->pad2.kind < PAD_KIND_COUNT ? app->pad2.kind : PAD_KIND_OTHER);
    held = padmap_to_roles(k, app_face_layout(app, k), app->pad2.buttons);
  }
  if (app->remote2_held && !app_time_reached(now, app->remote2_until)) held |= app->remote2_held;
  return held;
}

void app_on_pad2_press(app_t* app, pad_kind_t kind, uint32_t raw, uint32_t raw_held, uint32_t now, fx_list_t* fx) {
  if ((unsigned)kind >= PAD_KIND_COUNT) kind = PAD_KIND_OTHER;
  face_layout_t layout = app_face_layout(app, kind);
  uint32_t b = padmap_to_roles(kind, layout, raw), held = padmap_to_roles(kind, layout, raw_held) | b;
  const app_def_t* a = apps_by_view(app->view);
  // Player 2 never answers a prompt or a CONNECT request, never opens the menu: only two-player games hear it.
  if (pair_waiting(app) || app->rst.screen || !a || !a->press2) {
    LOG_D(TAG, "player 2 press 0x%05x ignored (view %s has no player 2)", (unsigned)b, app_view_name(app->view));
    return;
  }
  LOG_I(TAG, "player 2 press 0x%05x held=0x%05x view=%s", (unsigned)b, (unsigned)held, app_view_name(app->view));
  app->now_ms = now;
  app->last_input_ms = now;  // a two-player game in progress: no screensaver
  for (uint32_t bit = 1; b; bit <<= 1)
    if (b & bit) {
      b &= ~bit;
      a->press2(app, (button_t)bit, held, now, fx);
    }
}

void app_on_press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  const view_t was = app->view;
  app->now_ms = now;
  app->held = held;
  LOG_I(TAG, "press 0x%05x held=0x%05x view=%s", (unsigned)b, (unsigned)held, app_view_name(app->view));
  if (overlay_press(app, b, now, fx)) {  // CONNECT <computer>? takes every press while it's up
    app->last_input_ms = now;
    return;
  }
  if (app_idle_press(app, now)) return;  // the screen was off / the screensaver came on by itself: this press only wakes
  const app_def_t* a = apps_by_view(app->view);
  if (b == BTN_PS) {
    menu_open(app);
  } else if (b == BTN_CREATE) {  // shortcut: controller test on/off
    app->view = app->view == VIEW_DIAG ? VIEW_HOME : VIEW_DIAG;
    LOG_I(TAG, "controller test %s", app->view == VIEW_DIAG ? "on" : "off");
  } else if (app->view == VIEW_PROMPT && app->focus_pending >= 0 && app->pending[app->focus_pending].used) {
    prompts_press(app, b, held, fx);
  } else if (app->view == VIEW_NEXT && app->focus_poll >= 0 && app->polls[app->focus_poll].used) {
    prompts_poll_press(app, b, now, fx);
  } else if (app->view == VIEW_MENU) {
    menu_press(app, b, now, fx);
  } else if (app->view == VIEW_STOP) {
    claude_press_stop(app, b, now, fx);
  } else if (app->view == VIEW_BOOT) {
    app->view = VIEW_HOME;  // a connected controller pressed something: skip the countdown
    LOG_I(TAG, "pairing window skipped");
  } else if (a) {
    if (a->press) a->press(app, b, held, now, fx);
  } else {
    claude_press_home(app, b, held, now, fx);
  }
  app_view_left(app, was, fx);
  app_update_lightbar(app, fx);
}

void app_on_tick(app_t* app, uint32_t now, fx_list_t* fx) {
  app->now_ms = now;
  overlay_tick(app, now);
  for (int i = 0; i < apps_count(); i++) {
    const app_def_t* h = apps_at(i);
    if (h->hidden_tick && h->view != app->view) h->hidden_tick(app, now);
  }
  const app_def_t* a = apps_by_view(app->view);
  if (a && a->tick) a->tick(app, now, fx);
  app_wifi_setup_tick(app, now, fx);
  prompts_tick(app, now, fx);
  app_idle_tick(app, now, fx);
  app_update_lightbar(app, fx);
}

void app_render(const app_t* app, fb_t* fb, uint32_t now_ms) {
  fb_clear(fb);
  if (overlay_render(app, fb, now_ms)) return;
  if (app_screen_dark(app)) return;  // SCREEN OFF AFTER: black until a press, a prompt or Claude activity
  if (app_settings_render_preview(app, fb, now_ms)) return;  // the web page is matching colours
  const app_def_t* a = apps_by_view(app->view);
  if (a) {
    a->render(app, fb, now_ms);
  } else if (app->view == VIEW_MENU) {
    menu_render(app, fb, now_ms);
  } else if (app->view == VIEW_BOOT) {
    boot_render(app, fb, now_ms);
  } else if (app->view == VIEW_STOP) {
    view_claude_stop(app, fb, now_ms);
  } else if (app->view == VIEW_PROMPT && app->focus_pending >= 0 && app->pending[app->focus_pending].used) {
    view_claude_prompt(app, &app->pending[app->focus_pending], fb, now_ms);
  } else if (app->view == VIEW_NEXT && app->focus_poll >= 0 && app->polls[app->focus_poll].used) {
    view_claude_next(app, &app->polls[app->focus_poll], fb, now_ms);
  } else {
    if (app->read_mode) view_claude_read(app, fb, now_ms);  // △: the same session, its words in big letters
    else view_claude_home(app, fb, now_ms);
    overlay_render_hint(app, fb, now_ms);
  }
}
