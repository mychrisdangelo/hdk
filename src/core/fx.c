// Effect constructors: see core/fx.h for the contract.
#include "core/fx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"

static const char* TAG = "fx";

// Next free slot, or NULL (logged) when the list is full.
static fx_t* fx_slot(fx_list_t* fx, fx_kind_t kind) {
  if (!fx) return NULL;
  if (fx->n >= FX_MAX) {
    LOG_E(TAG, "effect list full (%d); dropping effect kind %d", FX_MAX, (int)kind);
    return NULL;
  }
  fx_t* f = &fx->v[fx->n++];
  memset(f, 0, sizeof(*f));
  f->kind = kind;
  return f;
}

void fx_reply_json(fx_list_t* fx, uint32_t req_id, int status, char* body) {
  fx_t* f = fx_slot(fx, FX_REPLY);
  if (!f) {
    LOG_E(TAG, "dropping reply for req %u", (unsigned)req_id);
    free(body);
    return;
  }
  f->req_id = req_id;
  f->status = status;
  f->content_type = "application/json";
  f->body = body;
  f->body_len = body ? strlen(body) : 0;
}

void fx_push_reply(fx_list_t* fx, uint32_t req_id, int status, const char* content_type, char* body, size_t len) {
  fx_reply_json(fx, req_id, status, body);
  if (fx && fx->n && fx->v[fx->n - 1].body == body && fx->v[fx->n - 1].req_id == req_id) {
    fx->v[fx->n - 1].content_type = content_type;
    fx->v[fx->n - 1].body_len = len;
  }
}

void fx_pad(fx_list_t* fx, uint32_t rgb, uint16_t rumble_ms) {
  fx_t* f = fx_slot(fx, FX_PAD);
  if (!f) return;
  f->r = (uint8_t)(rgb >> 16);
  f->g = (uint8_t)(rgb >> 8);
  f->b = (uint8_t)rgb;
  f->rumble_ms = rumble_ms;
}

void fx_pad2(fx_list_t* fx, uint32_t rgb, uint16_t rumble_ms) {
  fx_t* f = fx_slot(fx, FX_PAD2);
  if (!f) return;
  f->r = (uint8_t)(rgb >> 16);
  f->g = (uint8_t)(rgb >> 8);
  f->b = (uint8_t)rgb;
  f->rumble_ms = rumble_ms;
}

void fx_bt_pair(fx_list_t* fx, bool on) {  // search for new controllers on/off
  fx_t* f = fx_slot(fx, FX_BT_PAIR);
  if (f) f->rumble_ms = on ? 1 : 0;
}

void fx_bt_forget(fx_list_t* fx) { fx_slot(fx, FX_BT_FORGET); }

void fx_clients_save(fx_list_t* fx) { fx_slot(fx, FX_CLIENTS_SAVE); }

void fx_reset_all(fx_list_t* fx) { fx_slot(fx, FX_RESET_ALL); }

void fx_pad_layout(fx_list_t* fx, uint8_t pad_kind, uint8_t face_layout) {
  fx_t* f = fx_slot(fx, FX_PAD_LAYOUT);
  if (!f) return;
  f->pad_kind = pad_kind;
  f->face_layout = face_layout;
}

const char* const DISPLAY_ORDERS[DISPLAY_ORDER_COUNT] = {"rgb", "rbg", "grb", "gbr", "brg", "bgr"};

void fx_display(fx_list_t* fx, uint8_t order) {
  fx_t* f = fx_slot(fx, FX_DISPLAY);
  if (f) f->display_order = order;
}

void fx_tidbyt_name(fx_list_t* fx, const char* nick) {
  fx_t* f = fx_slot(fx, FX_TIDBYT_NAME);
  if (f) snprintf(f->tidbyt_name, sizeof(f->tidbyt_name), "%s", nick ? nick : "");
}

void fx_wifi(fx_list_t* fx, wifi_op_t op, const char* ssid, const char* password) {
  fx_t* f = fx_slot(fx, FX_WIFI);
  if (!f) return;
  f->wifi_op = op;
  if (ssid) str_copy(f->ssid, sizeof(f->ssid), ssid);
  if (password) {
    f->body_len = strlen(password);
    f->body = malloc(f->body_len + 1);
    if (f->body) memcpy(f->body, password, f->body_len + 1);
    else LOG_E(TAG, "out of memory for the WiFi join (password not kept)");
  }
}

void fx_free(fx_list_t* fx) {
  for (int i = 0; i < fx->n; i++) {
    if (fx->v[i].kind == FX_WIFI && fx->v[i].body) {  // a WiFi password: wipe before freeing
      volatile char* p = fx->v[i].body;
      for (size_t k = 0; k < fx->v[i].body_len; k++) p[k] = 0;
    }
    if (fx->v[i].kind == FX_REPLY || fx->v[i].kind == FX_WIFI) free(fx->v[i].body);
    fx->v[i].body = NULL;
  }
  fx->n = 0;
}

void fx_settings(fx_list_t* fx, const settings_t* s) {
  for (int i = 0; i < fx->n; i++)  // one per list: the newest values replace an earlier entry
    if (fx->v[i].kind == FX_SETTINGS) {
      fx->v[i].settings = *s;
      return;
    }
  fx_t* f = fx_slot(fx, FX_SETTINGS);
  if (f) f->settings = *s;
}

void fx_tls(fx_list_t* fx, tls_op_t op, bool https_only) {
  fx_t* f = fx_slot(fx, FX_TLS);
  if (!f) return;
  f->tls_op = op;
  f->https_only = https_only;
}
