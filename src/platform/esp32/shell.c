#include "shell.h"

#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_flash.h>
#include <esp_image_format.h>
#include <esp_mac.h>
#include <esp_ota_ops.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <stdlib.h>
#include <string.h>

#include "core/pairing.h"
#include <nvs.h>
#include <esp_random.h>
#include "core/core.h"
#include "core/frame.h"
#include "core/perf.h"
#include "core/padmap.h"
#include "core/router.h"
#include <cJSON.h>
#include "http_wifi.h"
#include "tls_key.h"
#include "net.h"
#include "back_button_hw.h"
#include "display.h"
#include "pad.h"
#include "tether_uart.h"

static const char* TAG = "shell";

// Frames: FRAME_MS grid from core/frame.h (40 fps, rendered at grid time, pushed only when they changed).
#define STATS_MS 30000     // periodic health log
#define MAX_INFLIGHT 24    // parked (APP_MAX_PENDING) + requests being answered right now

typedef enum { EV_PRESS, EV_REQUEST, EV_CLOSED, EV_RESET, EV_PRESS2 } ev_type_t;
typedef struct {
  uint8_t type, transport, kind;  // kind: EV_PRESS controller kind (pad_kind_t)
  uint32_t a, b;     // press: button, held · request/closed: tag
  shell_req_t req;   // EV_REQUEST
} shell_ev_t;

typedef struct {
  bool used;
  uint32_t req_id, tag;
  uint8_t transport;
} inflight_t;

static QueueHandle_t s_q;
// In PSRAM: ~26KB that internal RAM (WiFi + BT + DMA) needs more. Only the shell task touches them, and the
// display driver gets a copy, so PSRAM's slower access costs nothing visible at 64x32.
EXT_RAM_BSS_ATTR static app_t s_app;  // owned by the shell task only
EXT_RAM_BSS_ATTR static fb_t s_fb;
EXT_RAM_BSS_ATTR static frame_dedupe_t s_shown;  // last frame handed to the panel
static frame_pacer_t s_pacer;
EXT_RAM_BSS_ATTR static perf_hist_t s_perf;  // each loop pass's CPU work (events + tick + render + push, minus the flip's sleep)
static uint32_t s_render_us_max;  // app_render + compare, max since the last health update
static inflight_t s_inflight[MAX_INFLIGHT];
static transport_reply_fn s_reply[TRANSPORT_COUNT];
static uint32_t s_next_req = 1;
static uint32_t s_frames, s_dropped_events;
static bool s_wifi_configured;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

void shell_register_transport(transport_id_t t, transport_reply_fn fn) { s_reply[t] = fn; }

// ---------------------------------------------------------------- posting (any task)

static bool post(const shell_ev_t* ev) {
  if (s_q && xQueueSend(s_q, ev, 0) == pdTRUE) return true;
  s_dropped_events++;
  ESP_LOGW(TAG, "event queue full; dropped event type %d", ev->type);
  return false;
}

bool shell_post_request(transport_id_t t, uint32_t tag, const shell_req_t* req) {
  shell_ev_t ev = {.type = EV_REQUEST, .transport = (uint8_t)t, .a = tag, .req = *req};
  return post(&ev);
}
bool shell_post_closed(transport_id_t t, uint32_t tag) {
  shell_ev_t ev = {.type = EV_CLOSED, .transport = (uint8_t)t, .a = tag};
  return post(&ev);
}
bool shell_post_reset(transport_id_t t) {
  shell_ev_t ev = {.type = EV_RESET, .transport = (uint8_t)t};
  return post(&ev);
}
bool shell_post_press(uint32_t button, uint32_t held, uint8_t kind) {
  shell_ev_t ev = {.type = EV_PRESS, .kind = kind, .a = button, .b = held};
  return post(&ev);
}

bool shell_post_press2(uint32_t button, uint32_t held, uint8_t kind) {
  shell_ev_t ev = {.type = EV_PRESS2, .kind = kind, .a = button, .b = held};
  return post(&ev);
}

// ---------------------------------------------------------------- effects

// WiFi status → app (setup network, join progress, scan list). Never copies a WiFi password; the setup
// network's own password is copied because the screen shows it.
static bool s_pair_open;  // PAIR CONTROLLER app is open

static void sync_net(void) {
  net_info_t ni;
  net_get_info(&ni);
  char host[48] = "";  // this unit's own name: claude-tidbyt-2374.local (what other computers should use)
  if (ni.mdns) snprintf(host, sizeof(host), "%s.local", ni.mdns_host);
  app_set_net_alias(&s_app, ni.friendly ? NET_HOSTNAME ".local" : "", ni.friendly_taken);
  app_set_wifi_enabled(&s_app, ni.enabled);
  app_set_setup(&s_app, ni.setup_ssid, ni.setup_pass, ni.setup_ip, ni.saved_ssid, ni.join_state, ni.join_ssid);
  static net_scan_t sc;
  net_get_scan(&sc);
  const char* names[NET_SCAN_MAX];
  for (int i = 0; i < sc.n; i++) names[i] = sc.ssid[i];
  app_set_scan(&s_app, sc.n, names, sc.rssi, sc.secure);
  app_set_network(&s_app, ni.setup ? "setup" : s_wifi_configured ? net_state_name(ni.state) : "", ni.ip, host);
  // The radio rule (planning §4a), in one place. Controller search is on when: the power-on pairing window is
  // showing, PAIR CONTROLLER is open, or no controller has ever paired (so you can't get locked out) — and never
  // while the setup network is up (inquiry starves it). pad.c searches at power-on: was = 1.
  // WiFi setup keeps the controller: its link is quieted (sniff mode, no searching, coex prefers WiFi). Only if
  // the user chose CONTROLLER OFF on the setup screen (a phone still can't find the network) is BT paused.
  pad_quiet(ni.setup);
  bool pad_off = ni.setup && app_setup_pad_off(&s_app);
  static bool pad_off_was;
  if (pad_off != pad_off_was) {
    ESP_LOGI(TAG, "radio rule: controller %s", pad_off ? "OFF for WiFi setup (user's choice)" : "allowed again");
    pad_off_was = pad_off;
  }
  pad_pause(pad_off);
  static int was = 1;
  int want = (s_pair_open || app_boot_searching(&s_app, now_ms()) || !pad_paired_once()) && !ni.setup;
  if (want != was) {
    pad_set_search(want);
    was = want;
  }
}

// Approved computers (pairing): one NVS blob "ctauth"/"clients". Tokens never logged.
// This unit's panel colour order (NVS "ctdisp"/"order", a DISPLAY_ORDERS index); some Gen1 panels are wired
// differently.
// This unit's Tidbyt name (NVS "ctunit"/"name"; "" = none), set from the web page to tell Tidbyts apart.
static void tidbyt_name_save(const char* nick) {
  nvs_handle_t h;
  esp_err_t e = nvs_open("ctunit", NVS_READWRITE, &h);
  if (e == ESP_OK) {
    e = nick[0] ? nvs_set_str(h, "name", nick) : nvs_erase_key(h, "name");
    if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;  // removing one that was never set
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) ESP_LOGI(TAG, "Tidbyt name saved: %s", nick[0] ? nick : "(none)");
  else ESP_LOGE(TAG, "Tidbyt name not saved: %s", esp_err_to_name(e));
}

static void tidbyt_name_load(void) {
  nvs_handle_t h;
  char v[APP_TIDBYT_NAME_MAX + 1] = "";
  size_t n = sizeof(v);
  if (nvs_open("ctunit", NVS_READONLY, &h) == ESP_OK) {
    if (nvs_get_str(h, "name", v, &n) != ESP_OK) v[0] = 0;
    nvs_close(h);
  }
  if (v[0] && !app_set_tidbyt_name(&s_app, v)) ESP_LOGW(TAG, "saved Tidbyt name ignored (not valid any more)");
  ESP_LOGI(TAG, "Tidbyt name loaded: %s", s_app.tidbyt_name[0] ? s_app.tidbyt_name : "(none)");
}

// ABOUT: facts that don't change while running (read once at boot), refreshed with the live numbers each second.
static device_info_t s_dev;

static void device_info_init(void) {
  uint8_t mac[6] = {0};
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK)
    snprintf(s_dev.mac, sizeof(s_dev.mac), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);
  else ESP_LOGW(TAG, "about: MAC not readable");
  uint32_t flash = 0;
  if (esp_flash_get_size(NULL, &flash) == ESP_OK) s_dev.flash_size = flash;
  else ESP_LOGW(TAG, "about: flash size not readable");
  const esp_partition_t* run = esp_ota_get_running_partition();
  if (run) {
    s_dev.app_slot = run->size;
    int64_t t0 = esp_timer_get_time();
    esp_image_metadata_t md = {0};
    const esp_partition_pos_t pos = {.offset = run->address, .size = run->size};
    if (esp_image_get_metadata(&pos, &md) == ESP_OK) s_dev.app_size = md.image_len;
    else ESP_LOGW(TAG, "about: firmware image size not readable");
    ESP_LOGI(TAG, "about: running from %s @0x%x (%u of %u bytes, read in %lld ms)", run->label, (unsigned)run->address,
             (unsigned)s_dev.app_size, (unsigned)run->size, (esp_timer_get_time() - t0) / 1000);
  } else ESP_LOGW(TAG, "about: running partition unknown");
  s_dev.known = true;
  ESP_LOGI(TAG, "about: mac %s, flash %u bytes, firmware %s %s built %s", s_dev.mac, (unsigned)s_dev.flash_size,
           APP_VERSION, app_build_commit(), app_build_date());
}

static void display_order_save(uint8_t order) {
  nvs_handle_t h;
  esp_err_t e = nvs_open("ctdisp", NVS_READWRITE, &h);
  if (e == ESP_OK) {
    nvs_erase_key(h, "swap_gb");  // the first version of this setting
    e = nvs_set_u8(h, "order", order);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) ESP_LOGI(TAG, "colour order saved: %s", DISPLAY_ORDERS[order % DISPLAY_ORDER_COUNT]);
  else ESP_LOGE(TAG, "colour order not saved: %s", esp_err_to_name(e));
}

static uint8_t display_order_load(void) {
  nvs_handle_t h;
  uint8_t v = 0;
  if (nvs_open("ctdisp", NVS_READONLY, &h) == ESP_OK) {
    if (nvs_get_u8(h, "order", &v) != ESP_OK || v >= DISPLAY_ORDER_COUNT) v = 0;
    nvs_close(h);
  }
  ESP_LOGI(TAG, "colour order loaded: %s", DISPLAY_ORDERS[v]);
  return v;
}

// SETTINGS (core/settings.h): one small blob NVS "ctset"/"v1" (settings_pack). Applied to the panel at boot and
// on every change: brightness (HUB75 OE time) and the colour gains.
static void settings_apply_display(const settings_t* st) {
  display_set_brightness(settings_panel_brightness(st->brightness));
  display_set_gains(st->gain[0], st->gain[1], st->gain[2]);
}

static void settings_save(const settings_t* st) {
  uint8_t blob[SET_PACKED_LEN];
  settings_pack(st, blob);
  nvs_handle_t h;
  esp_err_t e = nvs_open("ctset", NVS_READWRITE, &h);
  if (e == ESP_OK) {
    e = nvs_set_blob(h, "v1", blob, sizeof(blob));
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  char d[128];
  settings_describe(st, d, sizeof(d));
  if (e == ESP_OK) ESP_LOGI(TAG, "settings saved: %s", d);
  else ESP_LOGE(TAG, "settings not saved (%s): %s", esp_err_to_name(e), d);
}

static void settings_load(void) {
  settings_t st;
  uint8_t blob[SET_PACKED_LEN + 4];
  size_t n = sizeof(blob);
  nvs_handle_t h;
  bool found = false;
  if (nvs_open("ctset", NVS_READONLY, &h) == ESP_OK) {
    found = nvs_get_blob(h, "v1", blob, &n) == ESP_OK;
    nvs_close(h);
  }
  if (!found) {
    settings_defaults(&st);
    ESP_LOGI(TAG, "no saved settings: defaults");
  } else if (!settings_unpack(&st, blob, n)) ESP_LOGW(TAG, "saved settings unreadable (%u bytes, v%u): defaults", (unsigned)n, (unsigned)blob[0]);
  app_settings_loaded(&s_app, &st);
}

static void clients_save(void) {
  nvs_handle_t h;
  esp_err_t e = nvs_open("ctauth", NVS_READWRITE, &h);
  if (e == ESP_OK) {
    e = nvs_set_blob(h, "clients", s_app.clients, sizeof(s_app.clients));
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) ESP_LOGI(TAG, "approved computers saved (%d)", pair_client_count(&s_app));
  else ESP_LOGE(TAG, "saving approved computers FAILED: %s", esp_err_to_name(e));
}

static void clients_load(void) {
  static client_t buf[APP_MAX_CLIENTS];  // static: keep it off the stack
  size_t n = sizeof(buf);
  nvs_handle_t h;
  if (nvs_open("ctauth", NVS_READONLY, &h) != ESP_OK) {
    ESP_LOGI(TAG, "no approved computers yet");
    return;
  }
  esp_err_t e = nvs_get_blob(h, "clients", buf, &n);
  nvs_close(h);
  if (e == ESP_OK && n == sizeof(buf)) pair_load(&s_app, buf, APP_MAX_CLIENTS);
  else ESP_LOGW(TAG, "approved computers not loaded: %s (size %u, want %u)", esp_err_to_name(e), (unsigned)n, (unsigned)sizeof(buf));
  memset(buf, 0, sizeof(buf));
}

static void run_effects(fx_list_t* fx) {
  for (int i = 0; i < fx->n; i++) {
    fx_t* f = &fx->v[i];
    if (f->kind == FX_PAD) {
      pad_feedback(f->r, f->g, f->b, app_rumble_ms(&s_app, f->rumble_ms));  // RUMBLE off: light only
      continue;
    }
    if (f->kind == FX_PAD2) {
      pad_feedback2(f->r, f->g, f->b, app_rumble_ms(&s_app, f->rumble_ms));
      continue;
    }
    if (f->kind == FX_CLIENTS_SAVE) {
      clients_save();
      continue;
    }
    if (f->kind == FX_PAD_LAYOUT) {
      ESP_LOGI(TAG, "save face layout %s = %s", padmap_kind_id((pad_kind_t)f->pad_kind),
               padmap_layout_name((pad_kind_t)f->pad_kind, (face_layout_t)f->face_layout));
      pad_layout_save(f->pad_kind, f->face_layout);
      continue;
    }
    if (f->kind == FX_TIDBYT_NAME) {
      tidbyt_name_save(f->tidbyt_name);
      continue;
    }
    if (f->kind == FX_SETTINGS) {
      settings_apply_display(&f->settings);
      settings_save(&f->settings);
      continue;
    }
    if (f->kind == FX_DISPLAY) {
      display_set_order(DISPLAY_ORDERS[f->display_order % DISPLAY_ORDER_COUNT]);
      display_order_save(f->display_order);
      continue;
    }
    if (f->kind == FX_TLS) {
      if (f->tls_op == TLS_SAVE_ONLY) {
        tls_only_save(f->https_only);
      } else {
        ESP_LOGW(TAG, "HTTPS key rotation asked");
        http_wifi_tls_rotate();
      }
      continue;
    }
    if (f->kind == FX_RESET_ALL) {
      ESP_LOGW(TAG, "RESET EVERYTHING confirmed on the Tidbyt");
      backbtn_reset_all();  // restarts; the wipe happens at boot
      continue;
    }
    if (f->kind == FX_BT_FORGET) {
      ESP_LOGI(TAG, "forget all controllers");
      pad_forget_all();
      continue;
    }
    if (f->kind == FX_BT_PAIR) {
      s_pair_open = f->rumble_ms != 0;
      ESP_LOGI(TAG, "PAIR CONTROLLER %s", s_pair_open ? "open" : "closed");
      sync_net();
      continue;
    }
    if (f->kind == FX_WIFI) {  // §4c setup network / join (password in body, never logged); NETWORK menu ON/OFF/FORGET
      static const char* const OPS[WIFI_OP_COUNT] = {"setup on", "setup off", "join", "wifi on", "wifi off", "forget", "scan", "scan end"};
      ESP_LOGI(TAG, "wifi op %s%s%s", (unsigned)f->wifi_op < WIFI_OP_COUNT ? OPS[f->wifi_op] : "?", f->wifi_op == WIFI_JOIN ? " " : "",
               f->wifi_op == WIFI_JOIN ? f->ssid : "");
      switch (f->wifi_op) {
        case WIFI_JOIN: net_join(f->ssid, f->body ? f->body : ""); break;
        case WIFI_SETUP_ON: net_setup(true); break;
        case WIFI_SETUP_OFF: net_setup(false); break;
        case WIFI_SCAN: net_scan(true); break;
        case WIFI_SCAN_END: net_scan(false); break;
        case WIFI_ON: net_enable(true); break;
        case WIFI_OFF: net_enable(false); break;
        case WIFI_FORGET: net_forget(); break;
      }
      sync_net();
      continue;
    }
    inflight_t* in = NULL;
    for (int k = 0; k < MAX_INFLIGHT && !in; k++)
      if (s_inflight[k].used && s_inflight[k].req_id == f->req_id) in = &s_inflight[k];
    if (!in) {
      ESP_LOGW(TAG, "reply for req %u but its transport request is gone", (unsigned)f->req_id);
      continue;
    }
    // Debug level: the transport logs the same answer ("tag N /path → 200 in Xms" / "answered tag N").
    ESP_LOGD(TAG, "reply req %u → %s tag %u: %d (%u bytes)", (unsigned)f->req_id,
             in->transport == TRANSPORT_USB ? "usb" : "wifi", (unsigned)in->tag, f->status, (unsigned)f->body_len);
    if (s_reply[in->transport]) {
      s_reply[in->transport](in->tag, f->status, f->content_type, f->body, f->body_len);
      f->body = NULL;  // ownership passed to the transport
    }
    in->used = false;
  }
  fx_free(fx);
}

static inflight_t* by_tag(uint8_t transport, uint32_t tag) {
  for (int k = 0; k < MAX_INFLIGHT; k++)
    if (s_inflight[k].used && s_inflight[k].transport == transport && s_inflight[k].tag == tag) return &s_inflight[k];
  return NULL;
}

static void close_inflight(inflight_t* in, const char* why, fx_list_t* fx) {
  ESP_LOGI(TAG, "req %u (tag %u) closed: %s", (unsigned)in->req_id, (unsigned)in->tag, why);
  in->used = false;
  app_on_request_closed(&s_app, in->req_id, now_ms(), fx);
}

// ---------------------------------------------------------------- events

static void on_request(const shell_ev_t* ev, fx_list_t* fx) {
  int slot = -1;
  for (int k = 0; k < MAX_INFLIGHT && slot < 0; k++)
    if (!s_inflight[k].used) slot = k;
  if (slot < 0) {
    ESP_LOGE(TAG, "too many requests in flight; answering 503 to tag %u", (unsigned)ev->a);
    if (s_reply[ev->transport]) {
      static const char busy[] = "{\"error\":\"busy\"}";
      char* b = malloc(sizeof(busy));
      if (b) memcpy(b, busy, sizeof(busy));
      s_reply[ev->transport](ev->a, 503, "application/json", b, b ? sizeof(busy) - 1 : 0);
    }
    free(ev->req.block);
    return;
  }
  uint32_t id = s_next_req++;
  s_inflight[slot] = (inflight_t){.used = true, .req_id = id, .tag = ev->a, .transport = ev->transport};
  ESP_LOGI(TAG, "req %u: %s %s host=%s (%u bytes)", (unsigned)id, ev->req.method, ev->req.path,
           ev->req.host ? ev->req.host : "-", (unsigned)ev->req.body_len);
  int before = app_pending_count(&s_app);
  http_req_t r = {.method = ev->req.method, .path = ev->req.path, .body = ev->req.body,
                  .body_len = ev->req.body_len, .token = ev->req.token, .host = ev->req.host, .req_id = id,
                  .trusted = ev->transport == TRANSPORT_USB && !ev->req.relayed,  // the cable is physical access; WiFi and
                                                                           // bridge-relayed requests never are
                  .setup_link = ev->transport == TRANSPORT_WIFI && ev->req.setup_link,
                  .secure = ev->transport == TRANSPORT_WIFI && ev->req.secure};  // only the TLS server sets it
  router_handle(&s_app, &r, now_ms(), fx);
  if (app_pending_count(&s_app) > before)
    ESP_LOGI(TAG, "req %u parked: waiting for a button (%d waiting)", (unsigned)id, app_pending_count(&s_app));
  free(ev->req.block);
}

// One effect list for the whole task (~1.3 KB, off the 10 KB stack). Used strictly one call at a time: handle()
// and the tick each fill it, run_effects() empties it; nothing in run_effects re-enters the core's entry points.
EXT_RAM_BSS_ATTR static fx_list_t s_fx;

static void handle(const shell_ev_t* ev) {
  fx_list_t* fx = &s_fx;
  fx->n = 0;
  switch (ev->type) {
    case EV_PRESS:
      app_on_pad_press(&s_app, (pad_kind_t)ev->kind, ev->a, ev->b, now_ms(), fx);
      break;
    case EV_PRESS2:
      app_on_pad2_press(&s_app, (pad_kind_t)ev->kind, ev->a, ev->b, now_ms(), fx);
      break;
    case EV_REQUEST:
      on_request(ev, fx);
      break;
    case EV_CLOSED: {
      inflight_t* in = by_tag(ev->transport, ev->a);
      if (in) close_inflight(in, "client gone", fx);
      else ESP_LOGI(TAG, "close for unknown tag %u (already answered)", (unsigned)ev->a);
      break;
    }
    case EV_RESET: {
      int n = 0;
      for (int k = 0; k < MAX_INFLIGHT; k++)
        if (s_inflight[k].used && s_inflight[k].transport == ev->transport) {
          close_inflight(&s_inflight[k], "bridge reset", fx);
          n++;
        }
      ESP_LOGI(TAG, "transport %d reset: dropped %d request(s)", ev->transport, n);
      break;
    }
  }
  run_effects(fx);
}

// ---------------------------------------------------------------- render + stats

static void render(uint32_t t) {
  pad_info_t pi;  // the core's Controller test reads the latest pad state from app_t
  pad_info(&pi);
  app_set_pad(&s_app, &pi.state, pi.name, pi.report_hz);
  pad_info_t p2;
  pad_info2(&p2);
  app_set_pad2(&s_app, &p2.state, p2.name);
  app_set_pad_link(&s_app, pi.max_gap_ms, pi.found);  // the page's Controller section
  int64_t t0 = esp_timer_get_time();
  app_render(&s_app, &s_fb, t);
  bool changed = frame_dedupe_changed(&s_shown, &s_fb);
  uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
  if (us > s_render_us_max) s_render_us_max = us;
  if (changed) display_push(s_fb.px);  // unchanged frame: skip the ~2 ms pixel write + ~10 ms flip wait
  s_frames++;
}

// HTTPS facts + stats from the HTTPS server (its own tasks) into app->tls. https_only stays the core's.
static void sync_tls(void) {
  http_wifi_tls_t t;
  http_wifi_tls_info(&t);
  tls_info_t* a = &s_app.tls;
  if (t.on != a->on || strcmp(t.pin, a->pin) || t.key_serial != a->key_serial)
    ESP_LOGI(TAG, "HTTPS %s (key #%u, pin %s)", t.on ? "on" : "off", (unsigned)t.key_serial, t.pin[0] ? t.pin : "-");
  a->on = t.on;
  a->rotating = t.rotating || (a->rotating && !t.on);  // the core set it; it clears once HTTPS is back with a new key
  if (t.on && t.key_serial != a->key_serial) a->rotating = false;
  a->port = t.port;
  memcpy(a->pin, t.pin, sizeof(a->pin));
  a->key_serial = t.key_serial;
  a->key_gen_ms = t.key_gen_ms;
  a->handshakes = t.handshakes;
  a->handshake_fail = t.handshake_fail;
  a->hs_us_last = t.hs_us_last;
  a->hs_us_avg = t.hs_us_avg;
  a->hs_us_max = t.hs_us_max;
  a->sessions_now = t.sessions_now;
  a->sessions_max = t.sessions_max;
  a->sess_internal_max = t.sess_internal_max;
  a->sess_psram_max = t.sess_psram_max;
  a->stack_free_min = t.stack_free_min;
  a->http_sockets = t.http_sockets;
  a->https_sockets = t.https_sockets;
}

// Every task's stack high-water mark (bytes never used), as JSON: {"shell":8280,"btstack":1940,...}. The lowest
// one is logged when it changes, so a task creeping towards overflow shows up in the log before it crashes.
static int task_stacks_json(char* out, size_t cap, uint32_t* lowest, char* lowest_name, size_t name_cap) {
  enum { MAX_TASKS = 24 };
  static TaskStatus_t st[MAX_TASKS];  // ~1 KB, the shell task's only (not on its stack)
  UBaseType_t n = uxTaskGetSystemState(st, MAX_TASKS, NULL);
  int len = snprintf(out, cap, "{");
  *lowest = UINT32_MAX;
  for (UBaseType_t i = 0; i < n && len < (int)cap - 40; i++) {
    uint32_t free_b = (uint32_t)st[i].usStackHighWaterMark;  // ESP-IDF: bytes
    len += snprintf(out + len, cap - len, "%s\"%.15s\":%u", i ? "," : "", st[i].pcTaskName, (unsigned)free_b);
    if (free_b < *lowest && strcmp(st[i].pcTaskName, "IDLE0") && strcmp(st[i].pcTaskName, "IDLE1")) {
      *lowest = free_b;
      snprintf(lowest_name, name_cap, "%s", st[i].pcTaskName);
    }
  }
  if (n == 0) ESP_LOGW(TAG, "uxTaskGetSystemState: no tasks (more than %d?)", MAX_TASKS);
  len += snprintf(out + len, cap - len, "}");
  return (int)n;
}

static void update_health(void) {
  static char stacks[640];
  static uint32_t logged_lowest = UINT32_MAX;
  uint32_t lowest;
  char lowest_name[16] = "";
  int ntasks = task_stacks_json(stacks, sizeof(stacks), &lowest, lowest_name, sizeof(lowest_name));
  if (lowest + 256 < logged_lowest) {  // a new low (by a margin, so it doesn't chatter)
    ESP_LOGI(TAG, "lowest task stack headroom: %s %u B free (%d tasks)", lowest_name, (unsigned)lowest, ntasks);
    logged_lowest = lowest;
  }
  perf_summary_t ps;
  perf_window(&s_perf, &ps);
  pad_info_t pi;
  pad_info(&pi);
  tether_stats_t ts;
  tether_uart_stats(&ts);
  net_info_t ni;
  net_get_info(&ni);
  http_wifi_stats_t hs;
  http_wifi_stats(&hs);
  display_stats_t ds;
  display_stats(&ds);
  net_poll();  // lost claude-tidbyt.local to another Tidbyt? (mDNS)
  sync_net();
  snprintf(s_app.health_extra, sizeof(s_app.health_extra),
           "{\"heap_internal\":%u,\"heap_psram\":%u,\"heap_min_internal\":%u,\"pad\":%s,\"pad2\":%s,\"battery\":%u,"
           "\"pad_hz\":%u,\"pad_gap_ms\":%u,\"usb_rx\":%u,\"usb_bad\":%u,\"usb_tx\":%u,\"frames\":%u,\"diag\":%s,"
           "\"rssi\":%d,\"wifi_connects\":%u,\"wifi_disconnects\":%u,\"wifi_reason\":%u,"
           "\"http_req\":%u,\"http_parked\":%u,\"http_parked_max\":%u,\"http_hangups\":%u,\"http_413\":%u,"
           "\"http_busy\":%u,\"http_send_fail\":%u,\"http_trimmed\":%u,"
           "\"frames_pushed\":%u,\"frames_unchanged\":%u,\"frames_late\":%u,"
           "\"render_us_max\":%u,\"push_us_max\":%u,\"flip_us_max\":%u,\"panel_hz\":%u,\"stack_free_shell\":%u,"
           "\"mac\":\"%s\",\"flash_size\":%u,\"app_size\":%u,\"app_slot\":%u,"
           "\"heap_largest_internal\":%u,\"heap_dma\":%u,\"heap_largest_dma\":%u,\"heap_largest_psram\":%u,"
           "\"panel_dma\":%u,\"frame_us\":{\"n\":%u,\"p50\":%u,\"p99\":%u,\"max\":%u,\"total\":%u,"
           "\"over_25ms\":%u,\"worst\":%u},\"tasks\":%d,\"stacks\":%s}",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), pi.state.connected ? "true" : "false",
           s_app.pad2.connected ? "true" : "false",
           pi.state.battery, (unsigned)pi.report_hz, (unsigned)pi.max_gap_ms, (unsigned)ts.rx_requests,
           (unsigned)ts.rx_bad, (unsigned)ts.tx_answers, (unsigned)s_frames, s_app.view == VIEW_DIAG ? "true" : "false",
           ni.state == NET_UP ? ni.rssi : 0, (unsigned)ni.connects, (unsigned)ni.disconnects, ni.last_reason,
           (unsigned)hs.requests, (unsigned)hs.parked_now, (unsigned)hs.parked_max, (unsigned)hs.hangups,
           (unsigned)hs.too_large, (unsigned)hs.rejected, (unsigned)hs.send_fail, (unsigned)hs.trimmed_bytes,
           (unsigned)s_shown.pushed, (unsigned)s_shown.unchanged, (unsigned)s_pacer.skipped,
           (unsigned)s_render_us_max, (unsigned)ds.draw_us_max, (unsigned)ds.flip_us_max, (unsigned)ds.refresh_hz,
           (unsigned)uxTaskGetStackHighWaterMark(NULL), s_dev.mac, (unsigned)s_dev.flash_size, (unsigned)s_dev.app_size,
           (unsigned)s_dev.app_slot, (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM), (unsigned)ds.dma_bytes, (unsigned)ps.count,
           (unsigned)ps.p50_us, (unsigned)ps.p99_us, (unsigned)ps.max_us, (unsigned)ps.total, (unsigned)ps.over_budget,
           (unsigned)ps.worst_us, ntasks, stacks);
  if (strlen(s_app.health_extra) + 1 >= sizeof(s_app.health_extra))
    ESP_LOGE(TAG, "health JSON truncated at %u bytes: grow app_t.health_extra", (unsigned)sizeof(s_app.health_extra));
  s_render_us_max = 0;
  sync_tls();
  s_dev.heap_internal = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  s_dev.heap_min_internal = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  s_dev.heap_psram = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  s_dev.stack_free = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
  s_dev.frames = s_frames;
  s_dev.frames_late = s_pacer.skipped;
  app_set_device_info(&s_app, &s_dev);
}

static void shell_task(void* arg) {
  (void)arg;
  uint32_t next_health = 0, next_stats = now_ms() + STATS_MS;
  frame_pacer_init(&s_pacer, now_ms());
  ESP_LOGI(TAG, "app task running (frame %dms grid, pushes only changed frames)", FRAME_MS);
  for (;;) {
    uint32_t t = now_ms();
    TickType_t wait = pdMS_TO_TICKS(frame_pacer_wait_ms(&s_pacer, t));
    shell_ev_t ev;
    bool got = xQueueReceive(s_q, &ev, wait) == pdTRUE;
    int64_t work0 = esp_timer_get_time();  // the pass's work starts after the wait…
    uint32_t flip0 = display_flip_us_total();  // …and the panel flip's sleep (waiting for the scan) isn't work
    if (got) {
      handle(&ev);
      while (xQueueReceive(s_q, &ev, 0) == pdTRUE) handle(&ev);
    }
    t = now_ms();
    s_fx.n = 0;
    backbtn_loop(&s_app, t, &s_fx);
    app_on_tick(&s_app, t, &s_fx);
    run_effects(&s_fx);
    if ((int32_t)(t - next_health) >= 0) {
      update_health();
      next_health = t + 1000;
    }
    uint32_t frame_t;
    if (frame_pacer_due(&s_pacer, t, &frame_t)) render(frame_t);  // grid time: animation phase never jitters
    perf_add(&s_perf, (uint32_t)(esp_timer_get_time() - work0) - (display_flip_us_total() - flip0));
    if ((int32_t)(t - next_stats) >= 0) {
      pad_info_t pi;
      pad_info(&pi);
      ESP_LOGI(TAG, "stats: frame work since boot: %u passes, %u over 25 ms, worst %u us; largest internal block %u",
               (unsigned)s_perf.total, (unsigned)s_perf.over_budget, (unsigned)s_perf.worst_us,
               (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
      ESP_LOGI(TAG, "stats: sessions=%d pending=%d frames=%u (pushed %u, late %u) dropped_events=%u heap_int=%u "
               "(min %u) psram=%u wifi=%s ip=%s pad=%s %uHz max_gap=%ums",
               app_session_count(&s_app), app_pending_count(&s_app), (unsigned)s_frames, (unsigned)s_shown.pushed,
               (unsigned)s_pacer.skipped, (unsigned)s_dropped_events,
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), s_app.net_state[0] ? s_app.net_state : "n/a",
               s_app.net_ip[0] ? s_app.net_ip : "-", pi.state.connected ? "on" : "off", (unsigned)pi.report_hz,
               (unsigned)pi.max_gap_ms);
      next_stats = t + STATS_MS;
    }
  }
}

// cJSON allocates one small node per JSON value; a big hook would exhaust internal RAM (BT + WiFi + HUB75 DMA
// live there), so the parser's allocations go to PSRAM.
static void* psram_malloc(size_t n) {
  void* p = heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!p) ESP_LOGE(TAG, "cJSON: out of memory (%u bytes)", (unsigned)n);
  return p;
}

int shell_start(const char* token, const char* transport_label) {
  cJSON_Hooks hooks = {.malloc_fn = psram_malloc, .free_fn = free};
  cJSON_InitHooks(&hooks);
  app_init(&s_app, now_ms());
  {
    char unit[8];
    net_unit_id(unit, sizeof(unit));  // MAC → "2374": TIDBYT 2374 on screens, health and the page
    app_set_unit(&s_app, unit);
  }
  tidbyt_name_load();
  device_info_init();
  s_app.rng = esp_random;  // hardware RNG (true random while the radio is on) for pairing tokens
  backbtn_boot();  // first: a confirmed RESET EVERYTHING wipes before anything saved is loaded
  clients_load();
  for (int k = 0; k < PAD_KIND_COUNT; k++) {  // CONTROLLER SETTINGS: saved face layouts per controller kind
    int l = pad_layout_load(k);
    if (l >= 0) app_set_face_layout(&s_app, (pad_kind_t)k, (face_layout_t)l);
  }
  {
    pad_info_t pi;  // labels follow the kind before the first frame (pad.c keeps the last kind)
    pad_info(&pi);
    app_set_pad(&s_app, &pi.state, pi.name, pi.report_hz);
  }
  // No button on the Tidbyt: power-on = 30 s pairing window. Countdown screen only if nothing ever paired;
  // otherwise straight to normal and the search runs quietly (a stolen/forgotten controller can re-pair).
  app_boot_window(&s_app, now_ms(), 30000, !pad_paired_once());
  snprintf(s_app.transport, sizeof(s_app.transport), "%s", transport_label ? transport_label : "usb");
  s_wifi_configured = transport_label && strstr(transport_label, "wifi");
  if (token && token[0]) {
    snprintf(s_app.token, sizeof(s_app.token), "%s", token);
    ESP_LOGI(TAG, "auth: WiFi requests need X-Tidbyt-Token (%u chars; value not logged); USB is trusted",
             (unsigned)strlen(token));
  } else {
    ESP_LOGW(TAG, "auth: NO token — the API is open to anyone who can reach it");
  }
  s_q = xQueueCreate(32, sizeof(shell_ev_t));
  if (!s_q) {
    ESP_LOGE(TAG, "queue alloc failed");
    return 1;
  }
  if (display_initialize()) {
    ESP_LOGE(TAG, "display_initialize failed — continuing headless (API still works)");
  } else {
    ESP_LOGI(TAG, "HUB75 display initialised");
  }
  s_app.display_order = display_order_load();
  display_set_order(DISPLAY_ORDERS[s_app.display_order]);
  settings_load();
  settings_apply_display(&s_app.set);
  s_app.tls.https_only = tls_only_load();  // HTTPS ONLY (the key itself is loaded by http_wifi's tls task)
  frame_dedupe_reset(&s_shown);
  // Above httpd (prio 5, also core 1): rendering + the reducer are short; a large hook body being read/trimmed by
  // httpd must not delay a frame.
  if (xTaskCreatePinnedToCore(shell_task, "shell", SHELL_STACK_BYTES, NULL, 6, NULL, 1) != pdPASS) {
    ESP_LOGE(TAG, "failed to start shell task");
    return 1;
  }
  ESP_LOGI(TAG, "shell started (decide timeout %us)", (unsigned)(s_app.decide_timeout_ms / 1000));
  return 0;
}
