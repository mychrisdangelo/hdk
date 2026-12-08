// CONTROLLER SETTINGS: the connected controller's name + kind; ←/→ (or △) flips which face button confirms,
// saved per controller kind (FX_PAD_LAYOUT → NVS). The d-pad and △ never swap, so you can't lose the way back.
// Owns app->face_layout (and the app_pad_kind / app_face_layout lookups every screen uses for button labels).
#include <stdio.h>
#include <string.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"
#include "core/util.h"

static const char* TAG = "app.padset";

pad_kind_t app_pad_kind(const app_t* app) {
  return app->pad.kind < PAD_KIND_COUNT ? (pad_kind_t)app->pad.kind : PAD_KIND_OTHER;
}

const char* app_button_label(const app_t* app, button_t role) {
  pad_kind_t k = app_pad_kind(app);
  const char* n = padmap_button_name(k, app_face_layout(app, k), role);
  if (!strcmp(n, "CROSS")) return "\xe2\x9c\x95";     // ✕
  if (!strcmp(n, "CIRCLE")) return "\xe2\x97\x8b";    // ○
  if (!strcmp(n, "TRIANGLE")) return "\xe2\x96\xb3";  // △
  if (!strcmp(n, "SQUARE")) return "\xe2\x96\xa1";    // □
  return n;
}

face_layout_t app_face_layout(const app_t* app, pad_kind_t kind) {
  if ((unsigned)kind >= PAD_KIND_COUNT) kind = PAD_KIND_OTHER;
  return app->face_layout[kind] == FACE_CONFIRM_RIGHT ? FACE_CONFIRM_RIGHT : FACE_CONFIRM_BOTTOM;
}

void app_set_face_layout(app_t* app, pad_kind_t kind, face_layout_t layout) {
  if ((unsigned)kind >= PAD_KIND_COUNT) {
    LOG_W(TAG, "face layout for unknown controller kind %d ignored", (int)kind);
    return;
  }
  app->face_layout[kind] = layout == FACE_CONFIRM_RIGHT ? FACE_CONFIRM_RIGHT : FACE_CONFIRM_BOTTOM;
  LOG_I(TAG, "face layout %s = %s (saved setting)", padmap_kind_id(kind), padmap_layout_name(kind, layout));
}

void app_set_pad(app_t* app, const pad_state_t* st, const char* name, uint32_t report_hz) {
  if (st->connected != app->pad.connected || st->kind != app->pad.kind)
    LOG_I(TAG, "controller %s: %s%s%s", st->connected ? "connected" : "gone", padmap_kind_id((pad_kind_t)(st->kind < PAD_KIND_COUNT ? st->kind : PAD_KIND_OTHER)),
          name && name[0] ? " " : "", name ? name : "");
  app->pad = *st;
  str_copy(app->pad_name, sizeof(app->pad_name), st->connected && name ? name : "");
  app->pad_hz = report_hz;
}

void app_set_pad2(app_t* app, const pad_state_t* st, const char* name) {
  if (st->connected != app->pad2.connected)
    LOG_I(TAG, "player 2 controller %s%s%s", st->connected ? "connected" : "gone", name && name[0] ? ": " : "",
          name ? name : "");
  app->pad2 = *st;
  str_copy(app->pad2_name, sizeof(app->pad2_name), st->connected && name ? name : "");
}

void app_set_pad_link(app_t* app, uint32_t gap_ms, const char* found) {
  if (found && found[0] && strcmp(found, app->pad_found)) LOG_I(TAG, "controller seen while searching: '%s'", found);
  str_copy(app->pad_found, sizeof(app->pad_found), found ? found : "");
  app->pad_gap_ms = gap_ms;
}

static void row(const app_t* app, char* label, size_t n, glyph_t* g, rgb_t* c) {
  (void)app;
  *g = GLYPH_PAD;
  *c = C_YELLOW;
  snprintf(label, n, "CONTROLLER SETTINGS");
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)now;
  (void)fx;
  app->view = VIEW_PADSET;
  pad_kind_t k = app_pad_kind(app);
  LOG_I(TAG, "menu → controller settings (%s%s, layout %s)", padmap_kind_id(k), app->pad.connected ? "" : ", not connected",
        padmap_layout_name(k, app_face_layout(app, k)));
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)now;
  pad_kind_t k = app_pad_kind(app);
  if (b == BTN_CIRCLE) {
    menu_open(app);
    return;
  }
  if (b != BTN_LEFT && b != BTN_RIGHT && b != BTN_TRIANGLE) return;
  face_layout_t now_l = app_face_layout(app, k);
  face_layout_t next = now_l == FACE_CONFIRM_RIGHT ? FACE_CONFIRM_BOTTOM : FACE_CONFIRM_RIGHT;
  app->face_layout[k] = (uint8_t)next;
  LOG_I(TAG, "controller settings: %s confirm button %s → %s (%s = yes, %s = back)", padmap_kind_id(k),
        padmap_layout_name(k, now_l), padmap_layout_name(k, next), padmap_button_name(k, next, BTN_CROSS),
        padmap_button_name(k, next, BTN_CIRCLE));
  fx_pad_layout(fx, (uint8_t)k, (uint8_t)next);
  fx_pad(fx, app->lightbar, 60);  // a tick (rumble on any controller that has it)
}

//   ⊞ CONTROLLER             header
//   SWITCH PRO - PRO CONTROLLER   kind + Bluetooth name (green) · or NOT CONNECTED (dim)
//   <    NINTENDO    >       the layout; ←/→ (or △) flips it
//   A YES      B BACK        what the buttons do now, drawn as this controller prints them
static void render(const app_t* app, fb_t* fb, uint32_t now) {
  pad_kind_t k = app_pad_kind(app);
  face_layout_t l = app_face_layout(app, k);
  fb_rect(fb, 0, 0, 64, 7, rgb(15, 45, 70));
  glyph_draw(fb, 1, 1, GLYPH_PAD, C_YELLOW);
  text_draw(fb, 9, 1, "CONTROLLER", C_WHITE);
  char line[64];
  if (app->pad.connected && app->pad_name[0]) snprintf(line, sizeof(line), "%s - %s", padmap_kind_name(k), app->pad_name);
  else if (app->pad.connected) snprintf(line, sizeof(line), "%s", padmap_kind_name(k));
  else snprintf(line, sizeof(line), "NOT CONNECTED - %s", padmap_kind_name(k));
  text_ticker(fb, 0, 9, 64, line, app->pad.connected ? C_GREEN : C_DIM, now);
  const char* name = padmap_layout_name(k, l);
  text_draw(fb, 0, 17, "<", C_DIM);
  text_draw(fb, 61, 17, ">", C_DIM);
  text_draw(fb, (64 - text_width(name)) / 2, 17, name, C_YELLOW);
  ui_role_btn(app, fb, 0, 25, BTN_CROSS, C_BLUE);
  text_draw(fb, 7, 25, "YES", C_WHITE);
  ui_role_btn(app, fb, 32, 25, BTN_CIRCLE, C_RED);
  text_draw(fb, 39, 25, "BACK", C_DIM);
}

const app_def_t APP_CONTROLLER_SETTINGS = {
    .view = VIEW_PADSET,
    .menu = MENU_APP_PADSET,
    .view_name = "controller_settings",
    .row_id = "controller_settings",
    .row = row,
    .open = open,
    .press = press,
    .render = render,
};
