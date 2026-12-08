#include "render.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>
#include <uni.h>  // BUTTON_*, DPAD_*, MISC_BUTTON_*

#include "core/ui/view_diag_pad.h"
#include "display.h"
#include "metrics.h"

static const char* TAG = "render";
#define W FB_W
#define H FB_H
static fb_t s_frame;
#define s_fb s_frame.px
static uint8_t s_last[FB_BYTES];  // last complete frame, for /api/v1/screen.ppm
static portMUX_TYPE s_last_mux = portMUX_INITIALIZER_UNLOCKED;

void render_copy_frame(uint8_t* out) {
  taskENTER_CRITICAL(&s_last_mux);
  memcpy(out, s_last, sizeof(s_last));
  taskEXIT_CRITICAL(&s_last_mux);
}

// Map Bluepad32 bits -> hardware-neutral core buttons (this adapter is what Phase 3 promotes to platform/esp32/gamepad.c).
static void to_core(const pad_snapshot_t* s, pad_state_t* p) {
  memset(p, 0, sizeof(*p));
  p->connected = s->connected;
  uint32_t b = 0;
  if (s->dpad & DPAD_UP) b |= BTN_UP;
  if (s->dpad & DPAD_DOWN) b |= BTN_DOWN;
  if (s->dpad & DPAD_LEFT) b |= BTN_LEFT;
  if (s->dpad & DPAD_RIGHT) b |= BTN_RIGHT;
  if (s->buttons & BUTTON_A) b |= BTN_CROSS;
  if (s->buttons & BUTTON_B) b |= BTN_CIRCLE;
  if (s->buttons & BUTTON_X) b |= BTN_SQUARE;
  if (s->buttons & BUTTON_Y) b |= BTN_TRIANGLE;
  if (s->buttons & BUTTON_SHOULDER_L) b |= BTN_L1;
  if (s->buttons & BUTTON_SHOULDER_R) b |= BTN_R1;
  if (s->buttons & BUTTON_TRIGGER_L) b |= BTN_L2;
  if (s->buttons & BUTTON_TRIGGER_R) b |= BTN_R2;
  if (s->buttons & BUTTON_THUMB_L) b |= BTN_L3;
  if (s->buttons & BUTTON_THUMB_R) b |= BTN_R3;
  if (s->misc & MISC_BUTTON_SELECT) b |= BTN_CREATE;
  if (s->misc & MISC_BUTTON_START) b |= BTN_OPTIONS;
  if (s->misc & MISC_BUTTON_SYSTEM) b |= BTN_PS;
  if (s->misc & MISC_BUTTON_CAPTURE) b |= BTN_MUTE;
  p->buttons = b;
  p->lx = s->lx; p->ly = s->ly; p->rx = s->rx; p->ry = s->ry;
  p->l2 = s->l2; p->r2 = s->r2;
  p->battery = s->battery;
}

static void draw(const pad_snapshot_t* snap, int64_t now) {
  pad_state_t pad;
  to_core(snap, &pad);
  diag_status_t st = {
      .wifi_up = g_metrics.wifi_up,
      .http_active = now - g_metrics.last_http_us < 150000,
      .report_hz = g_metrics.report_hz,
  };
  view_diag_pad(&s_frame, &pad, &st, (uint32_t)(now / 1000));
}

static void render_task(void* arg) {
  (void)arg;
  int64_t rendered_edge = 0;
  pad_snapshot_t p;
  TickType_t last = xTaskGetTickCount();
  ESP_LOGI(TAG, "render loop running at ~60fps");
  for (;;) {
    pad_snapshot_get(&p);
    int64_t now = esp_timer_get_time();
    draw(&p, now);
    display_draw(s_fb, W, H, 3, 0, 1, 2);  // flips the DMA buffer
    taskENTER_CRITICAL(&s_last_mux);
    memcpy(s_last, s_fb, sizeof(s_fb));
    taskEXIT_CRITICAL(&s_last_mux);
    g_metrics.frames++;
    if (p.last_edge_us && p.last_edge_us != rendered_edge) {
      rendered_edge = p.last_edge_us;
      uint32_t ms = (uint32_t)((esp_timer_get_time() - p.last_edge_us) / 1000);
      g_metrics.edge_to_frame_last_ms = ms;
      if (ms > g_metrics.edge_to_frame_max_ms) g_metrics.edge_to_frame_max_ms = ms;
      ESP_LOGD(TAG, "edge->frame %ums", (unsigned)ms);
    }
    vTaskDelayUntil(&last, pdMS_TO_TICKS(16));
  }
}

int render_start(void) {
  if (display_initialize()) {
    ESP_LOGE(TAG, "display_initialize failed");
    return 1;
  }
  ESP_LOGI(TAG, "HUB75 display initialised");
  if (xTaskCreatePinnedToCore(render_task, "render", 4096, NULL, 5, NULL, 1) != pdPASS) {
    ESP_LOGE(TAG, "failed to start render task");
    return 1;
  }
  return 0;
}
