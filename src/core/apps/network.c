// NETWORK (how this Tidbyt is reachable + WIFI ON/OFF, SET UP WIFI, FORGET WIFI) and WIFI SETUP (§4c: the Tidbyt's
// own setup network). Owns the network + unit fields of app_t; the shell keeps them fresh with app_set_network /
// app_set_setup / app_set_scan / app_set_net_alias / app_set_wifi_enabled, and app_set_unit at boot.
// WiFi changes happen on the Tidbyt (this menu), from the Mac over USB (tb.py wifi) or on the setup network —
// never from the LAN.
#include <ctype.h>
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
    app->setup_since = app->now_ms;  // 0 = not known yet: the next tick starts the clock
    LOG_I(TAG, "WiFi setup is on: showing the setup screen");
  } else if (was_setup && !is_setup && app->view == VIEW_SETUP) {
    app->view = VIEW_HOME;   // joined (the home screen shows the new address) or setup cancelled
  }
  if (was_setup && !is_setup && app->setup_pad_off) {
    app->setup_pad_off = false;  // setup is over: the controller may come back
    LOG_I(TAG, "WiFi setup over: the controller may reconnect (press PS / HOME)");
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
  if (join_state && !strcmp(join_state, "joining") && strcmp(app->join_state, "joining") && app->setup_since)
    app->setup_since = app->now_ms;  // someone is using setup: restart the auto-cancel clock (0: next tick)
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
  else if (app->view == VIEW_SETUP) menu_open_network(app, MENU_NET_SETUP);  // back where SET UP WIFI was
}

bool app_setup_pad_off(const app_t* app) { return app->setup_pad_off && !strcmp(app->net_state, "setup"); }

uint32_t app_setup_left_ms(const app_t* app, uint32_t now) {
  if (strcmp(app->net_state, "setup") || !strcmp(app->join_state, "joining")) return 0;
  if (!app->setup_since) return APP_SETUP_IDLE_MS;  // clock starts on the next tick
  uint32_t used = now - app->setup_since;
  return used >= APP_SETUP_IDLE_MS ? 1 : APP_SETUP_IDLE_MS - used;
}

void app_wifi_setup_tick(app_t* app, uint32_t now, fx_list_t* fx) {
  if (strcmp(app->net_state, "setup")) {
    app->setup_since = 0;
    return;
  }
  if (!app->setup_since) app->setup_since = now ? now : 1;  // came up before the clock existed (e.g. boot)
  if (!strcmp(app->join_state, "joining") || now - app->setup_since < APP_SETUP_IDLE_MS) return;
  LOG_W(TAG, "WiFi setup idle for %u s: closing it%s", (unsigned)(APP_SETUP_IDLE_MS / 1000),
        app->setup_pad_off ? " so the controller can come back" : "");
  app->setup_since = 0;
  fx_wifi(fx, WIFI_SETUP_OFF, NULL, NULL);
  if (app->view == VIEW_SETUP) app->view = VIEW_HOME;
}

void app_wifi_join(app_t* app, const char* ssid, const char* password, fx_list_t* fx) {
  LOG_I(TAG, "WiFi join requested for '%s' (password %s, not logged)", ssid, password && password[0] ? "given" : "empty");
  str_copy(app->join_ssid, sizeof(app->join_ssid), ssid);
  str_copy(app->join_state, sizeof(app->join_state), "joining");
  fx_wifi(fx, WIFI_JOIN, ssid, password ? password : "");
}

// ---------------------------------------------------------------- unit identity + connection mode

void app_set_unit(app_t* app, const char* id) {
  str_copy(app->unit_id, sizeof(app->unit_id), id ? id : "");
  if (app->unit_id[0]) snprintf(app->unit_name, sizeof(app->unit_name), "TIDBYT %s", app->unit_id);
  else str_copy(app->unit_name, sizeof(app->unit_name), "TIDBYT");
  LOG_I(TAG, "this unit: %s", app->unit_name);
}

void app_set_net_alias(app_t* app, const char* alias, bool taken) {
  if (!alias) alias = "";
  if (strcmp(app->net_alias, alias) || app->net_alias_taken != taken)
    LOG_I(TAG, "friendly name: %s",
          alias[0] ? alias : taken ? "taken by another Tidbyt (this one answers only its own name)" : "-");
  str_copy(app->net_alias, sizeof(app->net_alias), alias);
  app->net_alias_taken = taken;
}

void app_set_wifi_enabled(app_t* app, bool on) {
  if (app->wifi_enabled != on) LOG_I(TAG, "WiFi setting: %s", on ? "ON" : "OFF (USB only)");
  app->wifi_enabled = on;
}

void app_wifi_enable(app_t* app, bool on, fx_list_t* fx) {
  LOG_I(TAG, "WIFI %s chosen on the Tidbyt%s", on ? "ON" : "OFF",
        on ? "" : ": USB only from now on (saved), radio free for Bluetooth");
  app->wifi_enabled = on;
  fx_wifi(fx, on ? WIFI_ON : WIFI_OFF, NULL, NULL);
  fx_pad(fx, app->lightbar, 60);
}

void app_wifi_forget(app_t* app, fx_list_t* fx) {
  LOG_I(TAG, "FORGET WIFI '%s' chosen on the Tidbyt: USB only until it is set up again", app->wifi_ssid);
  app->wifi_ssid[0] = 0;  // the shell confirms it through app_set_setup
  fx_wifi(fx, WIFI_FORGET, NULL, NULL);
  fx_pad(fx, app->lightbar, 60);
}

net_mode_t app_net_mode(const app_t* app) {
  if (!app->net_state[0]) return NET_MODE_NONE;
  if (!strcmp(app->net_state, "setup")) return NET_MODE_SETUP;
  if (!strcmp(app->net_state, "up") || !strcmp(app->net_state, "joining")) return NET_MODE_WIFI;
  return NET_MODE_USB;
}

const char* app_net_mode_id(net_mode_t m) {
  switch (m) {
    case NET_MODE_WIFI: return "wifi";
    case NET_MODE_USB: return "usb";
    case NET_MODE_SETUP: return "setup";
    default: return "none";
  }
}

void app_net_mode_text(const app_t* app, const char* sep, char* title, size_t tn, char* detail, size_t dn) {
  switch (app_net_mode(app)) {
    case NET_MODE_WIFI:
      snprintf(title, tn, "WiFi");
      if (app->net_ip[0])
        snprintf(detail, dn, "%s%s%s%sopen to computers on this network", app->net_ip, sep, app->wifi_ssid, sep);
      else snprintf(detail, dn, "%s%sconnecting...", app->wifi_ssid[0] ? app->wifi_ssid : "WiFi", sep);
      break;
    case NET_MODE_USB:
      snprintf(title, tn, "USB only");
      snprintf(detail, dn, "this Mac (bridge)%sfor debugging%s%s", sep, sep,
               !app->wifi_enabled ? "WiFi is off" : app->wifi_ssid[0] ? "WiFi not connected" : "no WiFi set up");
      break;
    case NET_MODE_SETUP:
      snprintf(title, tn, "Setting up WiFi");
      if (app->setup_ssid[0]) snprintf(detail, dn, "join %s%spassword on the Tidbyt", app->setup_ssid, sep);
      else snprintf(detail, dn, "starting the setup network...");
      break;
    default:
      snprintf(title, tn, "Simulator");
      snprintf(detail, dn, "direct HTTP%sno WiFi in this build", sep);
      break;
  }
}

static rgb_t mode_colour(const app_t* app) {
  switch (app_net_mode(app)) {
    case NET_MODE_WIFI: return app->net_ip[0] ? C_GREEN : C_AMBER;
    case NET_MODE_USB: return C_AMBER;
    case NET_MODE_SETUP: return C_YELLOW;
    default: return C_DIM;
  }
}

// ---------------------------------------------------------------- NETWORK (menu row → NETWORK level → details)

static bool in_menu(const app_t* app) { return app->net_state[0] != 0; }  // "" = this build/sim has no WiFi

// Home menu NETWORK row: the mode in a word or two ("WIFI HOMENET" / "USB ONLY - WIFI OFF" / "WIFI SETUP ON").
static void row(const app_t* app, char* out, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_DOT;
  *c = mode_colour(app);
  switch (app_net_mode(app)) {
    case NET_MODE_SETUP: snprintf(out, n, "WIFI SETUP ON"); break;
    case NET_MODE_WIFI:
      if (app->net_ip[0]) snprintf(out, n, "WIFI %s", app->net_ip);  // the address to connect to, always visible
      else snprintf(out, n, "WIFI CONNECTING");
      break;
    default:
      snprintf(out, n, "USB ONLY - %s", !app->wifi_enabled ? "WIFI OFF" : app->wifi_ssid[0] ? "NO WIFI" : "NO WIFI SET UP");
      break;
  }
  for (char* p = out; *p; p++) *p = (char)toupper((unsigned char)*p);
}

// ✕ on NETWORK: its own menu level (status · WIFI ON/OFF · SET UP WIFI · FORGET WIFI). Never touches the radio.
static void open(app_t* app, uint32_t now, fx_list_t* fx) {
  (void)now;
  (void)fx;
  LOG_I(TAG, "menu → NETWORK (mode %s, wifi=%s ip=%s)", app_net_mode_id(app_net_mode(app)), app->net_state,
        app->net_ip[0] ? app->net_ip : "-");
  menu_open_network(app, MENU_NET_STATUS);
}

int network_menu_items(const app_t* app, menu_item_t* out, int max) {
  int n = 0;
#define ADD(k) \
  if (n < max) out[n++] = (menu_item_t){.kind = (k), .session = -1}
  if (app->menu_level == MENU_LEVEL_FORGET) {
    ADD(MENU_FORGET_NO);
    ADD(MENU_FORGET_YES);
    return n;
  }
  const bool saved = app->wifi_ssid[0] != 0;
  ADD(MENU_NET_STATUS);
  if (saved || !app->wifi_enabled) ADD(MENU_NET_WIFI);  // nothing saved and on: SET UP WIFI is the way
  ADD(MENU_NET_CHOOSE);  // pick a network + type its password with the controller
  ADD(MENU_NET_SETUP);
  if (saved) ADD(MENU_NET_FORGET);
#undef ADD
  return n;
}

void network_row_look(const app_t* app, const menu_item_t* it, char* label, size_t n, glyph_t* g, rgb_t* c) {
  *g = GLYPH_DOT;
  *c = C_DIM;
  char title[24], detail[96];
  switch (it->kind) {
    case MENU_NET_STATUS:
      app_net_mode_text(app, " - ", title, sizeof(title), detail, sizeof(detail));
      snprintf(label, n, "%s - %s", title, detail);
      *c = mode_colour(app);
      break;
    case MENU_NET_WIFI:
      *g = app->wifi_enabled ? GLYPH_CHECK : GLYPH_DOT;
      *c = app->wifi_enabled ? C_GREEN : C_FAINT;
      snprintf(label, n, app->wifi_enabled ? "WIFI ON" : "WIFI OFF - USB ONLY");
      break;
    case MENU_NET_CHOOSE:
      *g = GLYPH_CHEVRON;
      *c = C_BLUE;
      snprintf(label, n, "CHOOSE WIFI - TYPE THE PASSWORD HERE");
      break;
    case MENU_NET_SETUP:
      *g = GLYPH_CHEVRON;
      *c = C_BLUE;
      snprintf(label, n, app->wifi_ssid[0] ? "CHANGE WIFI FROM A PHONE" : "SET UP WIFI FROM A PHONE");
      break;
    case MENU_NET_FORGET:
      *c = C_RED;
      snprintf(label, n, "FORGET WIFI");
      break;
    case MENU_FORGET_NO:
      *g = GLYPH_CHEVRON;
      *c = C_GREEN;
      snprintf(label, n, "NO - KEEP IT");
      break;
    case MENU_FORGET_YES:
      *c = C_RED;
      snprintf(label, n, "YES - FORGET %s", app->wifi_ssid);
      break;
    default: label[0] = 0; break;
  }
}

void network_choose(app_t* app, const menu_item_t* it, uint32_t now, fx_list_t* fx) {
  (void)now;
  switch (it->kind) {
    case MENU_NET_STATUS:
      LOG_I(TAG, "NETWORK → details");
      app->view = VIEW_NET;
      break;
    case MENU_NET_WIFI: app_wifi_enable(app, !app->wifi_enabled, fx); break;
    case MENU_NET_CHOOSE: wifi_pick_open(app, now, fx); break;
    case MENU_NET_SETUP: app_wifi_setup(app, true, fx); break;
    case MENU_NET_FORGET: menu_push_forget(app); break;
    case MENU_FORGET_NO:
      LOG_I(TAG, "FORGET WIFI? no: kept '%s'", app->wifi_ssid);
      menu_pop(app);
      break;
    case MENU_FORGET_YES:
      app_wifi_forget(app, fx);
      menu_pop(app);
      break;
    default: break;
  }
}

static void press(app_t* app, button_t b, uint32_t held, uint32_t now, fx_list_t* fx) {
  (void)held;
  (void)now;
  (void)fx;
  if (b == BTN_CIRCLE) menu_open_network(app, MENU_NET_STATUS);  // back to the NETWORK level
}

// NETWORK details: which Tidbyt, how it's reached, its name on the network.
//   TIDBYT 2374                         header (this unit)
//   WIFI HOMENET                        mode (green; amber USB ONLY / connecting; yellow SETTING UP WIFI)
//   192.168.1.42 CLAUDE-TIDBYT-2374...  what computers use (scrolls); USB: THIS MAC (BRIDGE) - FOR DEBUGGING
//   ○ BACK
static void render(const app_t* app, fb_t* fb, uint32_t now) {
  fb_rect(fb, 0, 0, 64, 7, rgb(15, 45, 70));
  glyph_draw(fb, 1, 1, GLYPH_DOT, mode_colour(app));
  text_draw(fb, 8, 1, app->unit_name, C_WHITE);
  char title[24], detail[96], line[160];
  app_net_mode_text(app, " - ", title, sizeof(title), detail, sizeof(detail));
  net_mode_t m = app_net_mode(app);
  if (m == NET_MODE_WIFI) snprintf(line, sizeof(line), "%s %s", title, app->wifi_ssid);
  else snprintf(line, sizeof(line), "%s", title);
  text_ticker(fb, 0, 9, 64, line, mode_colour(app), now);
  if (m == NET_MODE_WIFI && app->net_ip[0])
    snprintf(line, sizeof(line), "%s %s%s%s - OPEN TO COMPUTERS ON THIS NETWORK", app->net_ip, app->net_host,
             app->net_alias[0] ? " + " : "", app->net_alias);
  else snprintf(line, sizeof(line), "%s", detail);
  text_ticker(fb, 0, 17, 64, line, m == NET_MODE_WIFI ? C_CYAN : C_DIM, now);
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
  if (b == BTN_SQUARE && !strcmp(app->net_state, "setup") && !app->setup_pad_off) {
    // Fallback: the controller stays connected during setup (its link is quieted); if a phone still can't find
    // the network, give WiFi the whole radio. Nothing on the controller works after this: setup ends by a join,
    // by the 5-minute auto-close, or by the setup page.
    app->setup_pad_off = true;
    LOG_W(TAG, "WiFi setup: controller turned OFF by choice (phone can't see the network); back when setup ends");
    return;
  }
  if (b != BTN_CIRCLE) return;
  // ○ closes the app = the setup network goes away (radio too, if nothing is saved)
  if (strcmp(app->join_state, "joining")) app_wifi_setup(app, false, fx);
  else {
    LOG_I(TAG, "leaving the setup screen mid-join; setup closes when the join finishes");
    menu_open(app);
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
    // address for 5 s, then one lap of the note. The controller stays connected during setup (quieted link), so
    // the note says how to close and the fallback; once the user turned it off, how setup ends by itself.
    uint32_t t = now % 20000;
    if (t >= 5000) {
      uint32_t left = app_setup_left_ms(app, now);
      if (app->setup_pad_off)
        snprintf(line, sizeof(line), "CONTROLLER OFF DURING SETUP - CLOSES BY ITSELF IN %u:%02u", (unsigned)(left / 60000),
                 (unsigned)(left / 1000 % 60));
      else
        snprintf(line, sizeof(line), "%s CLOSES SETUP - PHONE CAN'T SEE THE NETWORK? %s TURNS THE CONTROLLER OFF",
                 ui_role_name(app, BTN_CIRCLE), ui_role_name(app, BTN_SQUARE));
      text_ticker(fb, 0, 25, 64, line, app->setup_pad_off ? C_AMBER : C_CYAN, t - 5000);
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
