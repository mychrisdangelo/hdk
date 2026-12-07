// CHOOSE WIFI, all on the Tidbyt with the controller (NETWORK → CHOOSE WIFI). Unlike SET UP WIFI (a phone joins
// the Tidbyt's own network), the radio stays a plain station, so the controller stays connected throughout.
//
//   VIEW_WIFI_PICK  the networks from a scan, strongest first: ↑/↓ move · ✕ choose · △ scan again · ○ back
//   VIEW_WIFI_KEYS  the password keyboard (secure networks):
//                   d-pad / stick move · ✕ type · □ delete · △ show / hide · L1 / R1 keyboard page · OPTIONS join · ○ back
//
// The 3x5 LED font has no lower case, so case is shown by colour: lower case cyan, UPPER CASE white, digits and
// symbols yellow (on the keys and in the typed password). The password is never logged and is wiped when you
// leave the keyboard or the join works. WiFi is still never changeable from the LAN (no endpoint does this).
#include <stdio.h>
#include <string.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/util.h"
#include "core/ui/widgets.h"

static const char* TAG = "app.wifipick";

#define KEY_COLS 10
#define KEY_ROWS 4
#define KEY_PAGES 3
#define RESCAN_MS 8000u  // a fresh scan this often while the list is open
#define REVEAL_MS 1200u  // the last character typed shows this long

static const char* const PAGES[KEY_PAGES][KEY_ROWS] = {
    {"abcdefghij", "klmnopqrst", "uvwxyz0123", "456789.-_@"},
    {"ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ!#$%", "&*+=?/:;,~"},
    {"()[]{}<>'\"", "^`|\\ !?#$%", "0123456789", ".,-_@&*+=/"},
};
static const char* const PAGE_TAG[KEY_PAGES] = {"abc", "ABC", "#+="};

static rgb_t char_colour(char ch) {
  if (ch >= 'a' && ch <= 'z') return C_CYAN;
  if (ch >= 'A' && ch <= 'Z') return C_WHITE;
  return C_YELLOW;
}

static void wipe_password(app_t* app) {
  memset(app->wpick.pw, 0, sizeof(app->wpick.pw));
  app->wpick.pw_len = 0;
  app->wpick.show = false;
}

// ---------------------------------------------------------------- entry from NETWORK

void wifi_pick_open(app_t* app, uint32_t now, fx_list_t* fx) {
  app->wpick.cursor = 0;
  app->wpick.scan_at = now;
  app->wpick.joined_here = false;
  wipe_password(app);
  fx_wifi(fx, WIFI_SCAN, NULL, NULL);
  app->view = VIEW_WIFI_PICK;
  LOG_I(TAG, "NETWORK → choose WiFi: scanning (%d network(s) known from the last scan)", app->n_scan);
}

static void back_to_network(app_t* app, fx_list_t* fx) {
  wipe_password(app);
  fx_wifi(fx, WIFI_SCAN_END, NULL, NULL);
  menu_open_network(app, MENU_NET_CHOOSE);
}

static void start_join(app_t* app, fx_list_t* fx) {
  app->wpick.joined_here = true;
  LOG_I(TAG, "join '%s' from the Tidbyt (%s, %u character password, not logged)", app->wpick.ssid,
        app->wpick.secure ? "secure" : "open", (unsigned)app->wpick.pw_len);
  str_copy(app->join_ssid, sizeof(app->join_ssid), app->wpick.ssid);
  str_copy(app->join_state, sizeof(app->join_state), "joining");
  fx_wifi(fx, WIFI_JOIN, app->wpick.ssid, app->wpick.secure ? app->wpick.pw : "");
  app->view = VIEW_WIFI_PICK;  // the list shows the join's progress
}

// ---------------------------------------------------------------- the list

static void pick_press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  int n = app->n_scan;
  switch (b) {
    case BTN_UP:
      if (n) app->wpick.cursor = (app->wpick.cursor + n - 1) % n;
      break;
    case BTN_DOWN:
      if (n) app->wpick.cursor = (app->wpick.cursor + 1) % n;
      break;
    case BTN_TRIANGLE:
      app->wpick.scan_at = now;
      fx_wifi(fx, WIFI_SCAN, NULL, NULL);
      LOG_I(TAG, "scan again (asked)");
      break;
    case BTN_CROSS: {
      if (!n) break;
      if (app->wpick.cursor >= n) app->wpick.cursor = n - 1;
      str_copy(app->wpick.ssid, sizeof(app->wpick.ssid), app->scan[app->wpick.cursor].ssid);
      app->wpick.secure = app->scan[app->wpick.cursor].secure;
      app->wpick.joined_here = false;
      if (!app->wpick.secure) {
        wipe_password(app);
        start_join(app, fx);  // an open network: no password to type
      } else {
        wipe_password(app);
        app->wpick.page = app->wpick.kx = app->wpick.ky = 0;
        app->view = VIEW_WIFI_KEYS;
        LOG_I(TAG, "chose '%s': password keyboard", app->wpick.ssid);
      }
      break;
    }
    case BTN_CIRCLE:
      LOG_I(TAG, "choose WiFi → NETWORK");
      back_to_network(app, fx);
      break;
    default: break;
  }
}

static void pick_tick(app_t* app, uint32_t now, fx_list_t* fx) {
  if (app->n_scan && app->wpick.cursor >= app->n_scan) app->wpick.cursor = app->n_scan - 1;
  bool joining = app->wpick.joined_here && !strcmp(app->join_state, "joining");
  if (!joining && now - app->wpick.scan_at >= RESCAN_MS) {  // keep the list fresh (signal bars move)
    app->wpick.scan_at = now;
    fx_wifi(fx, WIFI_SCAN, NULL, NULL);
  }
  if (app->wpick.joined_here && !strcmp(app->join_state, "ok") && app->wpick.pw_len) {
    LOG_I(TAG, "joined '%s': password wiped from the keyboard", app->wpick.ssid);
    wipe_password(app);
  }
}

static void bars(fb_t* fb, int x, int y, int rssi, rgb_t c) {  // 3 little signal bars, bottom-aligned on a 5px row
  int lit = rssi >= -60 ? 3 : rssi >= -72 ? 2 : 1;
  for (int i = 0; i < 3; i++) fb_rect(fb, x + i * 2, y + 4 - (i + 1) * 5 / 3, 1, (i + 1) * 5 / 3 + 1, i < lit ? c : C_FAINT);
}

static void lock(fb_t* fb, int x, int y, rgb_t c) {  // 3x5 padlock
  fb_px(fb, x + 1, y, c);
  fb_px(fb, x, y + 1, c);
  fb_px(fb, x + 2, y + 1, c);
  fb_rect(fb, x, y + 2, 3, 3, c);
}

static void pick_render(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(20, 50, 110));
  char line[80];
  const char* js = app->join_state;
  if (app->wpick.joined_here && !strcmp(js, "joining")) {
    snprintf(line, sizeof(line), "JOINING %s...", app->wpick.ssid);
    text_ticker(fb, 1, 1, 62, line, (now / 400) % 2 ? C_AMBER : rgb_dim(C_AMBER, 50), now);
  } else if (app->wpick.joined_here && !strcmp(js, "ok")) {
    snprintf(line, sizeof(line), "JOINED %s %s", app->wpick.ssid, app->net_ip);
    text_ticker(fb, 1, 1, 62, line, C_GREEN, now);
  } else if (app->wpick.joined_here && !strcmp(js, "failed")) {
    snprintf(line, sizeof(line), "COULDN'T JOIN %s - WRONG PASSWORD?", app->wpick.ssid);
    text_ticker(fb, 1, 1, 62, line, C_RED, now);
  } else {
    text_draw(fb, 1, 1, "CHOOSE WIFI", C_WHITE);
  }
  if (!app->n_scan) {
    text_draw(fb, 1, 12, "SCANNING...", (now / 500) % 2 ? C_DIM : C_FAINT);
    snprintf(line, sizeof(line), "%s = BACK", ui_role_name(app, BTN_CIRCLE));
    text_ticker(fb, 1, 24, 62, line, C_FAINT, now);
    return;
  }
  int first = app->wpick.cursor < 2 ? 0 : app->wpick.cursor - 2;  // 3 rows visible, the cursor kept on screen
  if (first > app->n_scan - 3) first = app->n_scan > 3 ? app->n_scan - 3 : 0;
  for (int r = 0; r < 3 && first + r < app->n_scan; r++) {
    int i = first + r, y = 9 + r * 8;
    bool sel = i == app->wpick.cursor;
    if (sel) fb_rect(fb, 0, y - 1, 64, 7, C_SELECT);
    rgb_t c = sel ? C_WHITE : C_DIM;
    bars(fb, 1, y, app->scan[i].rssi, sel ? C_GREEN : rgb_dim(C_GREEN, 50));
    if (sel) text_ticker(fb, 8, y, 50, app->scan[i].ssid, c, now);
    else text_draw_clip(fb, 8, y, app->scan[i].ssid, c, 8, 58);
    if (app->scan[i].secure) lock(fb, 60, y, sel ? C_AMBER : C_FAINT);
    if (!strcmp(app->scan[i].ssid, app->wifi_ssid)) fb_px(fb, 58, y + 2, C_GREEN);  // the saved one
  }
}

// ---------------------------------------------------------------- the keyboard

static void keys_press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  switch (b) {
    case BTN_LEFT: app->wpick.kx = (uint8_t)((app->wpick.kx + KEY_COLS - 1) % KEY_COLS); break;
    case BTN_RIGHT: app->wpick.kx = (uint8_t)((app->wpick.kx + 1) % KEY_COLS); break;
    case BTN_UP: app->wpick.ky = (uint8_t)((app->wpick.ky + KEY_ROWS - 1) % KEY_ROWS); break;
    case BTN_DOWN: app->wpick.ky = (uint8_t)((app->wpick.ky + 1) % KEY_ROWS); break;
    case BTN_L1: app->wpick.page = (uint8_t)((app->wpick.page + KEY_PAGES - 1) % KEY_PAGES); break;
    case BTN_R1: app->wpick.page = (uint8_t)((app->wpick.page + 1) % KEY_PAGES); break;
    case BTN_CROSS: {
      char ch = PAGES[app->wpick.page][app->wpick.ky][app->wpick.kx];
      if (app->wpick.pw_len + 1 >= sizeof(app->wpick.pw)) {
        LOG_W(TAG, "password full (%u characters)", (unsigned)app->wpick.pw_len);
        break;
      }
      app->wpick.pw[app->wpick.pw_len++] = ch;
      app->wpick.pw[app->wpick.pw_len] = 0;
      app->wpick.typed_at = now;
      break;
    }
    case BTN_SQUARE:
      if (app->wpick.pw_len) app->wpick.pw[--app->wpick.pw_len] = 0;
      app->wpick.typed_at = 0;
      break;
    case BTN_TRIANGLE:
      app->wpick.show = !app->wpick.show;
      LOG_I(TAG, "password %s", app->wpick.show ? "shown" : "hidden");
      break;
    case BTN_OPTIONS:
      if (app->wpick.pw_len < 8) {  // WPA2 needs 8+; say so instead of a slow failed join
        LOG_I(TAG, "join refused: password has %u characters, WPA needs 8 or more", (unsigned)app->wpick.pw_len);
        app->wpick.typed_at = 0;
        app->wpick.show = app->wpick.show;  // (no change; the screen says why)
        break;
      }
      start_join(app, fx);
      break;
    case BTN_CIRCLE:
      LOG_I(TAG, "keyboard → network list (password wiped)");
      wipe_password(app);
      app->view = VIEW_WIFI_PICK;
      break;
    default: break;
  }
}

static void keys_render(const app_t* app, fb_t* fb, uint32_t now) {
  // top line: the password so far (dots, the newest character for a moment, or all of it with △) + page tag
  fb_rect(fb, 0, 0, 64, 7, rgb(20, 50, 110));
  int n = app->wpick.pw_len;
  if (!n) {
    char hint[160];
    snprintf(hint, sizeof(hint), "PASSWORD FOR %s - %s TYPE - %s DELETE - %s/%s KEYS - %s SHOW - %s JOIN",
             app->wpick.ssid, ui_role_name(app, BTN_CROSS), ui_role_name(app, BTN_SQUARE), ui_role_name(app, BTN_L1),
             ui_role_name(app, BTN_R1), ui_role_name(app, BTN_TRIANGLE), ui_role_name(app, BTN_OPTIONS));
    text_ticker(fb, 1, 1, 49, hint, C_DIM, now);
  } else {
    int first = n > 12 ? n - 12 : 0;  // 12 characters fit before the page tag: keep the end in view
    int x = 1;
    bool reveal_last = app->wpick.typed_at && now - app->wpick.typed_at < REVEAL_MS;
    for (int i = first; i < n; i++, x += 4) {
      char ch = app->wpick.pw[i];
      if (app->wpick.show || (reveal_last && i == n - 1)) {
        char s[2] = {ch == ' ' ? '_' : ch, 0};
        text_draw(fb, x, 1, s, char_colour(ch));
      } else {
        fb_rect(fb, x + 1, 3, 1, 1, C_WHITE);  // a dot per character
      }
    }
    if (n < 8 && (now / 700) % 2) {
      char need[12];
      snprintf(need, sizeof(need), "%d", 8 - n);  // characters still needed before OPTIONS joins
      text_draw(fb, x + 1, 1, need, C_FAINT);
    }
  }
  // the font is upper case only: the tag takes its page's colour (cyan = lower case, white = UPPER, yellow = #+=)
  text_draw(fb, 52, 1, PAGE_TAG[app->wpick.page], char_colour(PAGES[app->wpick.page][0][0]));
  // the keys: 4 rows x 10, 6 px apart; the soft highlight on the one under the cursor
  for (int ky = 0; ky < KEY_ROWS; ky++)
    for (int kx = 0; kx < KEY_COLS; kx++) {
      char ch = PAGES[app->wpick.page][ky][kx];
      int x = 2 + kx * 6, y = 8 + ky * 6;
      bool sel = kx == app->wpick.kx && ky == app->wpick.ky;
      if (sel) fb_rect(fb, x - 1, y - 1, 5, 7, C_SELECT);
      rgb_t c = char_colour(ch);
      if (!sel) c = rgb_dim(c, 55);
      if (ch == ' ') {
        fb_rect(fb, x, y + 4, 3, 1, c);  // space: a little bar
      } else {
        char s[2] = {ch, 0};
        text_draw(fb, x, y, s, c);
      }
      if (sel) fb_rect(fb, x - 1, y + 5, 5, 1, C_WHITE);  // underline, as everywhere else
    }
  if (app_pending_count(app) > 0) glyph_draw(fb, 59, 9, GLYPH_BANG, rgb(255, 60, 200));
}

static void keys_leave(app_t* app, fx_list_t* fx) {
  (void)fx;
  if (app->view != VIEW_WIFI_PICK && app->view != VIEW_WIFI_KEYS && app->view != VIEW_PROMPT) {
    wipe_password(app);  // left for good (PS, the menu): nothing stays in memory
    LOG_I(TAG, "keyboard closed: password wiped");
  }
}

static void pick_leave(app_t* app, fx_list_t* fx) {
  if (app->view == VIEW_WIFI_KEYS || app->view == VIEW_PROMPT) return;  // still choosing
  wipe_password(app);
  fx_wifi(fx, WIFI_SCAN_END, NULL, NULL);
  LOG_I(TAG, "choose WiFi closed (%s)", app_view_name(app->view));
}

static bool never(const app_t* app) {
  (void)app;
  return false;
}

const app_def_t APP_WIFI_PICK = {
    .view = VIEW_WIFI_PICK,
    .menu = MENU_NONE,
    .view_name = "wifi_pick",
    .row_id = "wifi_pick",
    .in_menu = never,
    .press = pick_press,
    .tick = pick_tick,
    .leave = pick_leave,
    .render = pick_render,
};

const app_def_t APP_WIFI_KEYS = {
    .view = VIEW_WIFI_KEYS,
    .menu = MENU_NONE,
    .view_name = "wifi_keys",
    .row_id = "wifi_keys",
    .in_menu = never,
    .press = keys_press,
    .leave = keys_leave,
    .render = keys_render,
};
