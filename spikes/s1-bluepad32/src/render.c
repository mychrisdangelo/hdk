#include "render.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>
#include <uni.h>  // BUTTON_*, DPAD_*, MISC_BUTTON_*

#include "display.h"
#include "metrics.h"

static const char* TAG = "render";
#define W 64
#define H 32
static uint8_t s_fb[W * H * 3];
static uint8_t s_last[W * H * 3];  // last complete frame, for /api/v1/screen.ppm
static portMUX_TYPE s_last_mux = portMUX_INITIALIZER_UNLOCKED;

void render_copy_frame(uint8_t* out) {
  taskENTER_CRITICAL(&s_last_mux);
  memcpy(out, s_last, sizeof(s_last));
  taskEXIT_CRITICAL(&s_last_mux);
}

static void px(int x, int y, uint8_t r, uint8_t g, uint8_t b) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  uint8_t* p = &s_fb[(y * W + x) * 3];
  p[0] = r; p[1] = g; p[2] = b;
}
static void rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) px(x + i, y + j, r, g, b);
}
// lit = full colour, unlit = dim version so the layout is always visible
static void key(int x, int y, int w, int h, bool lit, uint8_t r, uint8_t g, uint8_t b) {
  if (lit) rect(x, y, w, h, r, g, b);
  else rect(x, y, w, h, r / 10, g / 10, b / 10);
}
static void stick(int cx, int cy, int16_t ax, int16_t ay, bool pressed) {
  rect(cx - 4, cy - 4, 9, 9, 8, 8, 12);
  int dx = ax * 4 / 512, dy = ay * 4 / 512;
  if (pressed) rect(cx + dx - 1, cy + dy - 1, 3, 3, 255, 255, 255);
  else px(cx + dx, cy + dy, 255, 210, 60);
}

static void draw(const pad_snapshot_t* p, int64_t now) {
  memset(s_fb, 0, sizeof(s_fb));
  // status row: wifi · bt · http activity
  key(0, 0, 2, 2, g_metrics.wifi_up, 60, 220, 130);
  bool blink = (now / 250000) % 2;
  key(3, 0, 2, 2, p->connected || blink, 90, 170, 255);
  key(6, 0, 2, 2, now - g_metrics.last_http_us < 150000, 255, 255, 255);
  // shoulders + analog triggers
  key(0, 4, 10, 1, p->buttons & BUTTON_SHOULDER_L, 200, 200, 210);
  key(54, 4, 10, 1, p->buttons & BUTTON_SHOULDER_R, 200, 200, 210);
  rect(0, 6, p->l2 * 10 / 1024, 1, 255, 138, 61);
  rect(64 - p->r2 * 10 / 1024, 6, p->r2 * 10 / 1024, 1, 255, 138, 61);
  // create / PS / options
  key(22, 4, 3, 2, p->misc & MISC_BUTTON_SELECT, 200, 200, 210);
  key(39, 4, 3, 2, p->misc & MISC_BUTTON_START, 200, 200, 210);
  key(30, 7, 4, 3, p->misc & MISC_BUTTON_SYSTEM, 255, 138, 61);
  // d-pad (left)
  key(8, 12, 3, 3, p->dpad & DPAD_UP, 220, 220, 230);
  key(8, 20, 3, 3, p->dpad & DPAD_DOWN, 220, 220, 230);
  key(4, 16, 3, 3, p->dpad & DPAD_LEFT, 220, 220, 230);
  key(12, 16, 3, 3, p->dpad & DPAD_RIGHT, 220, 220, 230);
  // face buttons (right): △ top, ○ right, ✕ bottom, □ left
  key(53, 12, 3, 3, p->buttons & BUTTON_Y, 60, 220, 130);
  key(57, 16, 3, 3, p->buttons & BUTTON_B, 255, 90, 106);
  key(53, 20, 3, 3, p->buttons & BUTTON_A, 90, 170, 255);
  key(49, 16, 3, 3, p->buttons & BUTTON_X, 255, 111, 216);
  // sticks
  stick(24, 21, p->lx, p->ly, p->buttons & BUTTON_THUMB_L);
  stick(39, 21, p->rx, p->ry, p->buttons & BUTTON_THUMB_R);
  // bottom row: report rate bar (1px = 4Hz) — dips here mean radio contention
  int hz = (int)g_metrics.report_hz;
  rect(0, 31, hz / 4 > 64 ? 64 : hz / 4, 1, 120, 90, 255);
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
