#include "shell.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <stdlib.h>
#include <string.h>

#include "core/app.h"
#include "core/router.h"
#include "core/ui/view_diag_pad.h"
#include "display.h"
#include "pad.h"
#include "tether_uart.h"

static const char* TAG = "shell";

#define FRAME_MS 33        // ~30fps is plenty for a 64x32 status display
#define STATS_MS 30000     // periodic health log
#define MAX_INFLIGHT 24    // parked (APP_MAX_PENDING) + requests being answered right now

typedef enum { EV_PRESS, EV_REQUEST, EV_CLOSED, EV_RESET } ev_type_t;
typedef struct {
  uint8_t type, transport;
  uint32_t a, b;     // press: button, held · request/closed: tag
  shell_req_t req;   // EV_REQUEST
} shell_ev_t;

typedef struct {
  bool used;
  uint32_t req_id, tag;
  uint8_t transport;
} inflight_t;

static QueueHandle_t s_q;
static app_t s_app;  // owned by the shell task only
static fb_t s_fb;
static inflight_t s_inflight[MAX_INFLIGHT];
static transport_reply_fn s_reply[TRANSPORT_COUNT];
static uint32_t s_next_req = 1;
static bool s_diag;  // Diagnostics → Controller view (toggle with Create)
static uint32_t s_frames, s_dropped_events;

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
bool shell_post_press(uint32_t button, uint32_t held) {
  shell_ev_t ev = {.type = EV_PRESS, .a = button, .b = held};
  return post(&ev);
}

// ---------------------------------------------------------------- effects

static void run_effects(fx_list_t* fx) {
  for (int i = 0; i < fx->n; i++) {
    fx_t* f = &fx->v[i];
    if (f->kind == FX_PAD) {
      pad_feedback(f->r, f->g, f->b, f->rumble_ms);
      continue;
    }
    inflight_t* in = NULL;
    for (int k = 0; k < MAX_INFLIGHT && !in; k++)
      if (s_inflight[k].used && s_inflight[k].req_id == f->req_id) in = &s_inflight[k];
    if (!in) {
      ESP_LOGW(TAG, "reply for req %u but its transport request is gone", (unsigned)f->req_id);
      continue;
    }
    ESP_LOGI(TAG, "reply req %u → %s tag %u: %d (%u bytes)", (unsigned)f->req_id,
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

static void reply_frame(uint32_t req_id, fx_list_t* fx) {
  // In Diagnostics the screen is not app_render's: serve what is actually on the panel.
  static const char hdr[] = "P6\n64 32\n255\n";
  char* ppm = malloc(sizeof(hdr) - 1 + FB_BYTES);
  if (!ppm) return;
  memcpy(ppm, hdr, sizeof(hdr) - 1);
  memcpy(ppm + sizeof(hdr) - 1, s_fb.px, FB_BYTES);
  fx_push_reply(fx, req_id, 200, "image/x-portable-pixmap", ppm, sizeof(hdr) - 1 + FB_BYTES);
}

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
  if (s_diag && !strcmp(ev->req.method, "GET") && !strcmp(ev->req.path, "/api/v1/screen.ppm")) {
    reply_frame(id, fx);
  } else {
    http_req_t r = {.method = ev->req.method, .path = ev->req.path, .body = ev->req.body,
                    .body_len = ev->req.body_len, .token = ev->req.token, .host = ev->req.host, .req_id = id};
    router_handle(&s_app, &r, now_ms(), fx);
  }
  if (app_pending_count(&s_app) > before) {
    ESP_LOGI(TAG, "req %u parked: waiting for a button (%d waiting)", (unsigned)id, app_pending_count(&s_app));
    if (s_diag) {
      ESP_LOGI(TAG, "leaving Diagnostics: a decision needs you");
      s_diag = false;
    }
  }
  free(ev->req.block);
}

static void on_press(uint32_t button, uint32_t held, fx_list_t* fx) {
  if (button == BTN_CREATE) {
    s_diag = !s_diag;
    ESP_LOGI(TAG, "Diagnostics → Controller %s", s_diag ? "on" : "off");
    return;
  }
  if (s_diag) {
    if (button == BTN_PS || button == BTN_CIRCLE) s_diag = false;
    return;  // diagnostics just shows the pad; buttons don't drive Claude while it's up
  }
  app_on_press(&s_app, (button_t)button, held, now_ms(), fx);
}

static void handle(const shell_ev_t* ev) {
  fx_list_t fx = {.n = 0};
  switch (ev->type) {
    case EV_PRESS:
      on_press(ev->a, ev->b, &fx);
      break;
    case EV_REQUEST:
      on_request(ev, &fx);
      break;
    case EV_CLOSED: {
      inflight_t* in = by_tag(ev->transport, ev->a);
      if (in) close_inflight(in, "client gone", &fx);
      else ESP_LOGI(TAG, "close for unknown tag %u (already answered)", (unsigned)ev->a);
      break;
    }
    case EV_RESET: {
      int n = 0;
      for (int k = 0; k < MAX_INFLIGHT; k++)
        if (s_inflight[k].used && s_inflight[k].transport == ev->transport) {
          close_inflight(&s_inflight[k], "bridge reset", &fx);
          n++;
        }
      ESP_LOGI(TAG, "transport %d reset: dropped %d request(s)", ev->transport, n);
      break;
    }
  }
  run_effects(&fx);
}

// ---------------------------------------------------------------- render + stats

static void render(uint32_t t) {
  if (s_diag) {
    pad_info_t pi;
    pad_info(&pi);
    diag_status_t st = {.wifi_up = false, .http_active = false, .report_hz = pi.report_hz};
    view_diag_pad(&s_fb, &pi.state, &st, t);
  } else {
    app_render(&s_app, &s_fb, t);
  }
  display_draw(s_fb.px, FB_W, FB_H, 3, 0, 1, 2);
  s_frames++;
}

static void update_health(void) {
  pad_info_t pi;
  pad_info(&pi);
  tether_stats_t ts;
  tether_uart_stats(&ts);
  snprintf(s_app.health_extra, sizeof(s_app.health_extra),
           "{\"heap_internal\":%u,\"heap_psram\":%u,\"heap_min_internal\":%u,\"pad\":%s,\"battery\":%u,"
           "\"pad_hz\":%u,\"usb_rx\":%u,\"usb_bad\":%u,\"usb_tx\":%u,\"frames\":%u,\"diag\":%s}",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), pi.state.connected ? "true" : "false",
           pi.state.battery, (unsigned)pi.report_hz, (unsigned)ts.rx_requests, (unsigned)ts.rx_bad,
           (unsigned)ts.tx_answers, (unsigned)s_frames, s_diag ? "true" : "false");
}

static void shell_task(void* arg) {
  (void)arg;
  uint32_t next_frame = now_ms(), next_health = 0, next_stats = now_ms() + STATS_MS;
  ESP_LOGI(TAG, "app task running (frame %dms)", FRAME_MS);
  for (;;) {
    uint32_t t = now_ms();
    TickType_t wait = (int32_t)(next_frame - t) > 0 ? pdMS_TO_TICKS(next_frame - t) : 0;
    shell_ev_t ev;
    if (xQueueReceive(s_q, &ev, wait) == pdTRUE) {
      handle(&ev);
      while (xQueueReceive(s_q, &ev, 0) == pdTRUE) handle(&ev);
    }
    t = now_ms();
    fx_list_t fx = {.n = 0};
    app_on_tick(&s_app, t, &fx);
    run_effects(&fx);
    if ((int32_t)(t - next_health) >= 0) {
      update_health();
      next_health = t + 1000;
    }
    if ((int32_t)(t - next_frame) >= 0) {
      render(t);
      next_frame += FRAME_MS;
      if ((int32_t)(t - next_frame) > 0) next_frame = t + FRAME_MS;  // fell behind: don't spiral
    }
    if ((int32_t)(t - next_stats) >= 0) {
      ESP_LOGI(TAG, "stats: sessions=%d pending=%d frames=%u dropped_events=%u heap_int=%u psram=%u",
               app_session_count(&s_app), app_pending_count(&s_app), (unsigned)s_frames, (unsigned)s_dropped_events,
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
      next_stats = t + STATS_MS;
    }
  }
}

int shell_start(void) {
  app_init(&s_app, now_ms());
  snprintf(s_app.transport, sizeof(s_app.transport), "usb");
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
  if (xTaskCreatePinnedToCore(shell_task, "shell", 8192, NULL, 5, NULL, 1) != pdPASS) {
    ESP_LOGE(TAG, "failed to start shell task");
    return 1;
  }
  ESP_LOGI(TAG, "shell started (decide timeout %us)", (unsigned)(s_app.decide_timeout_ms / 1000));
  return 0;
}
