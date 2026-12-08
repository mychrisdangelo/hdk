// EFFECTS OUT — the core's only way to touch the world.
//
// The core (src/core) never does I/O. Every entry point (core/core.h lists them) takes an fx_list_t* and appends
// what should happen; the shell (device: platform/esp32/shell.c, host: host/sim_main.c) executes the list in order
// after the call returns, then calls fx_free(). Effects are executed on the core's own task, so a shell may call
// back into the core (e.g. app_set_network after FX_WIFI) but never re-enters an entry point mid-list.
//
//   kind             fields                         shell does (device)                     sim does
//   FX_REPLY         req_id status content_type     answers the parked/live request via    writes the HTTP
//                    body/body_len (owned)          its transport (USB tether / WiFi)      response / tether line
//   FX_PAD           r g b rumble_ms                lightbar colour (+ rumble) on the pad  logs it
//   FX_PAD2          r g b rumble_ms                the same on player 2's controller      logs it
//   FX_WIFI          wifi_op ssid body=password     net_setup / net_join (NVS on success)  fake network
//                    (WIFI_ON/OFF/FORGET)           net_enable / net_forget (NVS)
//   FX_BT_PAIR       on (rumble_ms != 0)            PAIR CONTROLLER open/closed → sync_net  logs it
//                                                   (the radio rule decides the BT search)
//   FX_BT_FORGET     —                              delete every controller bond           logs it
//   FX_CLIENTS_SAVE  —                              app->clients → NVS "ctauth"/"clients"  keeps them in memory
//   FX_PAD_LAYOUT    pad_kind face_layout           NVS "ctpad"/"lay_<kind>"               keeps it in memory
//   FX_DISPLAY       display_order                  panel colour order now + NVS "ctdisp"    logs it
//   FX_TIDBYT_NAME      Tidbyt name ("" = none)             NVS "ctunit"/"name"                     keeps it in memory
//   FX_SETTINGS      settings (brightness, gains,   panel brightness + colour gains now;   logs it
//                    saver/off, speed, rumble)      NVS "ctset"/"v1"
//   FX_TLS           tls_op https_only              SAVE_ONLY: NVS "cttls"/"only";         logs it (the sim's
//                                                   ROTATE: new key in NVS, HTTPS restarts  TLS front keeps its key)
//   FX_RESET_ALL     —                              mark "wipe" in NVS + restart; the boot   forgets clients,
//                                                   wipes WiFi, computers, controllers,      WiFi, layouts;
//                                                   layouts (keeps the colour order)          app_reset_done
//
// Rules: at most FX_MAX effects per call (a full list drops — and logs — the rest; a dropped reply's body is
// freed and its request then times out at the transport). Bodies are malloc'd and owned by the list until the
// shell takes them. A WiFi password travels only in FX_WIFI.body, is wiped by fx_free, and is never logged.
// Pure C: no ESP-IDF here.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/settings.h"

typedef enum { FX_REPLY, FX_PAD, FX_WIFI, FX_BT_PAIR, FX_BT_FORGET, FX_CLIENTS_SAVE, FX_PAD_LAYOUT, FX_DISPLAY, FX_TIDBYT_NAME, FX_RESET_ALL, FX_SETTINGS, FX_TLS, FX_PAD2 } fx_kind_t;
// FX_TLS: TLS_SAVE_ONLY saves https_only (NVS "cttls"/"only"); TLS_ROTATE makes a new key and restarts HTTPS.
typedef enum { TLS_SAVE_ONLY, TLS_ROTATE } tls_op_t;
// WIFI_ON / WIFI_OFF: the NETWORK menu's WIFI ON/OFF (saved; off = USB only, radio off). WIFI_FORGET: erase the
// saved network (and ignore one baked in from .env) → USB only until set up again. Never from the LAN.
typedef enum { WIFI_SETUP_ON, WIFI_SETUP_OFF, WIFI_JOIN, WIFI_ON, WIFI_OFF, WIFI_FORGET, WIFI_SCAN, WIFI_SCAN_END } wifi_op_t;
#define WIFI_OP_COUNT 8
typedef struct {
  fx_kind_t kind;
  // FX_REPLY
  uint32_t req_id;
  int status;
  const char* content_type;
  char* body;      // malloc'd; owned by the list — call fx_free() after executing effects
  size_t body_len;
  // FX_PAD (FX_BT_PAIR reuses rumble_ms as on/off)
  uint8_t r, g, b;
  uint16_t rumble_ms;
  // FX_WIFI: op; for WIFI_JOIN, ssid + password in body (malloc'd, NUL-terminated; wiped by fx_free; never log)
  wifi_op_t wifi_op;
  char ssid[33];
  // FX_PAD_LAYOUT: persist this kind's face layout (shell: NVS on the device)
  uint8_t pad_kind, face_layout;
  // FX_DISPLAY: this panel's colour order (DISPLAY_ORDERS index)
  uint8_t display_order;
  // FX_TIDBYT_NAME: this unit's Tidbyt name to save ("" = remove it)
  char tidbyt_name[16];
  // FX_SETTINGS: the whole settings record (apply the display parts now, save all of it)
  settings_t settings;
  // FX_TLS: what to do, and (TLS_SAVE_ONLY) the value to save
  tls_op_t tls_op;
  bool https_only;
} fx_t;

#define FX_MAX 16
typedef struct {
  fx_t v[FX_MAX];
  int n;
} fx_list_t;

// Constructors (the only code that appends to a list). Each logs when the list is full.
void fx_push_reply(fx_list_t* fx, uint32_t req_id, int status, const char* content_type, char* body, size_t len);
void fx_reply_json(fx_list_t* fx, uint32_t req_id, int status, char* body);  // body may be NULL (empty reply)
void fx_pad(fx_list_t* fx, uint32_t rgb, uint16_t rumble_ms);
void fx_pad2(fx_list_t* fx, uint32_t rgb, uint16_t rumble_ms);  // FX_PAD2: the same, on player 2's controller
void fx_bt_pair(fx_list_t* fx, bool on);
void fx_bt_forget(fx_list_t* fx);
void fx_clients_save(fx_list_t* fx);
void fx_pad_layout(fx_list_t* fx, uint8_t pad_kind, uint8_t face_layout);
void fx_display(fx_list_t* fx, uint8_t order);
void fx_tidbyt_name(fx_list_t* fx, const char* nick);
void fx_reset_all(fx_list_t* fx);
void fx_tls(fx_list_t* fx, tls_op_t op, bool https_only);
void fx_settings(fx_list_t* fx, const settings_t* s);  // apply + save (a later one in the same list wins)  // RESET EVERYTHING confirmed (back button)
// Panel colour orders: which source channel each wire gets. "brg" = send (b, r, g). Index 0 = normal.
#define DISPLAY_ORDER_COUNT 6
extern const char* const DISPLAY_ORDERS[DISPLAY_ORDER_COUNT];  // "rgb","rbg","grb","gbr","brg","bgr"
void fx_wifi(fx_list_t* fx, wifi_op_t op, const char* ssid, const char* password);
void fx_free(fx_list_t* fx);  // frees reply bodies, wipes + frees WiFi passwords, empties the list
