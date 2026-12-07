// NETWORK (info: how this Tidbyt is reachable) and WIFI SETUP (§4c, parked: the Tidbyt's own setup network).
// Owns the network fields of app_t; the shell keeps them fresh with app_set_network / app_set_setup / app_set_scan.
// Changing WiFi happens from the Mac (tb.py wifi over USB) or the setup page, never from the LAN.
#include <stdio.h>
#include <string.h>

#include "core/apps/apps.h"
#include "core/log.h"
#include "core/ui/widgets.h"
#include "core/util.h"

static const char* TAG = "app.net";

// ---------------------------------------------------------------- shell → app (network state)

void app_set_network(app_t* app, const char* state, const char* ip, const char* host) {
  if (!state) state = "";
  if (!ip) ip = "";
  if (!host) host = "";
  if (!strcmp(app->net_state, state) && !strcmp(app->net_ip, ip) && !strcmp(app->net_host, host)) return;
  LOG_I(TAG, "network %s -> %s%s%s", app->net_state[0] ? app->net_state : "-", state[0] ? state : "-", ip[0] ? " " : "", ip);
  bool was_setup = !strcmp(app->net_state, "setup"), is_setup = !strcmp(state, "setup");
  if (is_setup && !was_setup && app->view != VIEW_PROMPT) {
    app->view = VIEW_SETUP;  // show the setup network + password the moment it's up
    LOG_I(TAG, "WiFi setup is on: showing the setup screen");
  } else if (was_setup && !is_setup && app->view == VIEW_SETUP) {
    app->view = VIEW_HOME;   // joined (the home screen shows the new address) or setup cancelled
  }
  str_copy(app->net_state, sizeof(app->net_state), state);
  str_copy(app->net_ip, sizeof(app->net_ip), ip);
  str_copy(app->net_host, sizeof(app->net_host), host);
}

void app_set_setup(app_t* app, const char* setup_ssid, const char* setup_pass, const char* setup_ip,
                   const char* wifi_ssid, const char* join_state, const char* join_ssid) {
  if (strcmp(app->join_state, join_state ? join_state : ""))
    LOG_I(TAG, "wifi join %s -> %s (%s)", app->join_state[0] ? app->join_state : "-", join_state && join_state[0] ? join_state : "-",
          join_ssid && join_ssid[0] ? join_ssid : "-");
  if (strcmp(app->wifi_ssid, wifi_ssid ? wifi_ssid : ""))
    LOG_I(TAG, "saved WiFi network: '%s'", wifi_ssid && wifi_ssid[0] ? wifi_ssid : "(none)");
  str_copy(app->setup_ssid, sizeof(app->setup_ssid), setup_ssid ? setup_ssid : "");
  str_copy(app->setup_pass, sizeof(app->setup_pass), setup_pass ? setup_pass : "");
  str_copy(app->setup_ip, sizeof(app->setup_ip), setup_ip ? setup_ip : "");
  str_copy(app->wifi_ssid, sizeof(app->wifi_ssid), wifi_ssid ? wifi_ssid : "");
  str_copy(app->join_state, sizeof(app->join_state), join_state ? join_state : "");
  str_copy(app->join_ssid, sizeof(app->join_ssid), join_ssid ? join_ssid : "");
}

void app_set_scan(app_t* app, int n, const char* const* ssid, const int8_t* rssi, const bool* secure) {
  if (n > APP_SCAN_MAX) n = APP_SCAN_MAX;
  if (n < 0) n = 0;
  for (int i = 0; i < n; i++) {
    str_copy(app->scan[i].ssid, sizeof(app->scan[i].ssid), ssid[i]);
    app->scan[i].rssi = rssi[i];
    app->scan[i].secure = secure[i];
  }
  if (n != app->n_scan) LOG_I(TAG, "wifi scan: %d network(s)", n);
  app->n_scan = n;
}

void app_wifi_setup(app_t* app, bool on, fx_list_t* fx) {
  LOG_I(TAG, "WiFi setup %s requested", on ? "ON" : "OFF");
  fx_wifi(fx, on ? WIFI_SETUP_ON : WIFI_SETUP_OFF, NULL, NULL);
  if (on) app->view = VIEW_SETUP;
  else if (app->view == VIEW_SETUP) app->view = VIEW_MENU;
}

void app_wifi_join(app_t* app, const char* ssid, const char* password, fx_list_t* fx) {
  LOG_I(TAG, "WiFi join requested for '%s' (password %s, not logged)", ssid, password && password[0] ? "given" : "empty");
  str_copy(app->join_ssid, sizeof(app->join_ssid), ssid);
  str_copy(app->join_state, sizeof(app->join_state), "joining");
  fx_wifi(fx, WIFI_JOIN, ssid, password ? password : "");
}

// ---------------------------------------------------------------- NETWORK (menu row + info screen)

static bool in_menu(const app_t* app) { return app->net_state[0] != 0; }  // "" = this build/sim has no WiFi

// Home menu NETWORK row: "192.168.1.42" (green ⏺, fits 64px) / "WIFI JOINING" / "WIFI OFF".
static void row(const app_t* app, char* out, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_DOT;
  if (!strcmp(app->net_state, "setup")) {
    snprintf(out, n, "WIFI SETUP ON");
    *c = C_YELLOW;
  } else if (app->net_ip[0]) {
    snprintf(out, n, "%s", app->net_ip);
    *c = C_GREEN;
  } else if (!strcmp(app->net_state, "joining")) {
    snprintf(out, n, "WIFI JOINING");
    *c = C_AMBER;
  } else {
    snprintf(out, n, "WIFI OFF");
    *c = C_DIM;
  }
}

static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)now;
  (void)fx;
  // Info only. The phone setup network is parked (§4a): it pauses the controller and phones can't join it
  // reliably; WiFi comes from the Mac over USB (tb.py wifi).
  LOG_I(TAG, "menu → NETWORK info (wifi=%s ip=%s)", app->net_state, app->net_ip[0] ? app->net_ip : "-");
  app->view = VIEW_NET;
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)now;
  (void)fx;
  if (b == BTN_CIRCLE) menu_open(app);
}

// NETWORK: how this Tidbyt is reachable. Changing WiFi happens from the Mac: tb.py wifi (over USB).
static void render(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(15, 45, 70));
  glyph_draw(fb, 1, 1, GLYPH_DOT, C_BLUE);
  text_draw(fb, 8, 1, "NETWORK", C_WHITE);
  char line[96];
  if (app->net_ip[0]) {
    snprintf(line, sizeof(line), "WIFI %s", app->wifi_ssid[0] ? app->wifi_ssid : "");
    text_ticker(fb, 0, 9, 64, line, C_GREEN, now);
    text_ticker(fb, 0, 17, 64, app->net_ip, C_CYAN, now);
  } else {
    snprintf(line, sizeof(line), "WIFI %s", !strcmp(app->net_state, "joining") ? "JOINING..." : "OFF - USB ONLY");
    text_ticker(fb, 0, 9, 64, line, C_DIM, now);
    text_ticker(fb, 0, 17, 64, "SET IT FROM THE MAC: TB.PY WIFI", C_FAINT, now);
  }
  ui_role_btn(app, fb, 0, 25, BTN_CIRCLE, C_RED);
  text_draw(fb, 7, 25, "BACK", C_FAINT);
}

const app_def_t APP_NETWORK = {
    .view = VIEW_NET,
    .menu = MENU_INFO_NETWORK,
    .view_name = "network",
    .row_id = "network",
    .in_menu = in_menu,
    .row = row,
    .open = open,
    .press = press,
    .render = render,
};

// ---------------------------------------------------------------- WIFI SETUP (no menu row)

static bool never(const app_t* app) {
  (void)app;
  return false;
}

static void setup_press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)now;
  if (b != BTN_CIRCLE) return;
  // ○ closes the app = the setup network goes away (radio too, if nothing is saved)
  if (strcmp(app->join_state, "joining")) app_wifi_setup(app, false, fx);
  else {
    LOG_I(TAG, "leaving the setup screen mid-join; setup closes when the join finishes");
    app->view = VIEW_MENU;
  }
}

// WiFi setup (§4c): join the Tidbyt's own network with the password shown, then open the address.
//   WIFI SETUP              header
//   JOIN CLAUDE-TIDBYT-2374 (scrolls)
//   PASS K7QF3M9P
//   192.168.4.1             → or the join progress
static void setup_render(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(20, 50, 110));
  text_draw(fb, 1, 1, "WIFI SETUP", C_WHITE);
  if (strcmp(app->net_state, "setup") || !app->setup_ssid[0]) {  // asked for, not up yet
    text_ticker(fb, 0, 12, 64, "STARTING...", C_DIM, now);
    return;
  }
  char line[96];  // fits the longest message with a 32-char SSID
  snprintf(line, sizeof(line), "JOIN %s", app->setup_ssid);
  text_ticker(fb, 0, 9, 64, line, C_WHITE, now);
  text_draw(fb, 0, 17, "PASS", C_DIM);
  if (strlen(app->setup_pass) == 8) {  // "4827 1936": two groups are easier to read across a room and type
    char grp[10];
    snprintf(grp, sizeof(grp), "%.4s %.4s", app->setup_pass, app->setup_pass + 4);
    text_draw(fb, 19, 17, grp, C_YELLOW);
  } else {
    text_draw(fb, 19, 17, app->setup_pass, C_YELLOW);
  }
  if (!strcmp(app->join_state, "joining")) {
    snprintf(line, sizeof(line), "JOINING %s...", app->join_ssid);
    text_ticker(fb, 0, 25, 64, line, (now / 400) % 2 ? C_AMBER : rgb_dim(C_AMBER, 50), now);
  } else if (!strcmp(app->join_state, "failed")) {
    snprintf(line, sizeof(line), "COULDN'T JOIN %s - WRONG PASSWORD?", app->join_ssid);
    text_ticker(fb, 0, 25, 64, line, C_RED, now);
  } else if (!strcmp(app->join_state, "ok")) {
    snprintf(line, sizeof(line), "JOINED %s %s", app->join_ssid, app->net_ip);
    text_ticker(fb, 0, 25, 64, line, C_GREEN, now);
  } else {
    // the controller is paused while setup runs (one radio): alternate the address with how to get it back
    if ((now / 3000) % 3 == 2) {
      snprintf(line, sizeof(line), "CONTROLLER PAUSED - %s AFTER", ui_role_name(app, BTN_PS));
      text_ticker(fb, 0, 25, 64, line, C_DIM, now);
    } else text_draw(fb, 0, 25, app->setup_ip[0] ? app->setup_ip : "192.168.4.1", C_CYAN);
  }
}

const app_def_t APP_WIFI_SETUP = {
    .view = VIEW_SETUP,
    .menu = MENU_NONE,
    .view_name = "setup",
    .row_id = "setup",
    .in_menu = never,
    .open = NULL,
    .press = setup_press,
    .render = setup_render,
};
