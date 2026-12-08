#include "metrics.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_wifi.h>
#include <stdio.h>
#include <string.h>

static const char* TAG = "metrics";
metrics_t g_metrics;
static pad_snapshot_t s_pad;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

void pad_snapshot_get(pad_snapshot_t* out) {
  taskENTER_CRITICAL(&s_mux);
  *out = s_pad;
  taskEXIT_CRITICAL(&s_mux);
}

void pad_snapshot_update(const pad_snapshot_t* in) {
  taskENTER_CRITICAL(&s_mux);
  s_pad = *in;
  taskEXIT_CRITICAL(&s_mux);
}

void metrics_log_heap(const char* where) {
  ESP_LOGI(TAG, "heap[%s] internal free=%u min=%u largest=%u | dma free=%u | psram free=%u", where,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static void logger_task(void* arg) {
  const int period_ms = (int)(intptr_t)arg;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(period_ms));
    uint32_t reports = g_metrics.win_reports;
    g_metrics.win_reports = 0;
    g_metrics.max_gap_ms = g_metrics.win_max_gap_ms;
    g_metrics.win_max_gap_ms = 0;
    g_metrics.report_hz = reports * 1000 / period_ms;

    pad_snapshot_t p;
    pad_snapshot_get(&p);
    ESP_LOGI(TAG,
             "stats up=%llds wifi=%s rssi=%d http=%u | pad=%s '%s' bat=%u reports=%u hz=%u maxgap=%ums edges=%u "
             "| edge->frame last=%ums max=%ums frames=%u",
             esp_timer_get_time() / 1000000, g_metrics.wifi_up ? "up" : "down", g_metrics.rssi,
             (unsigned)g_metrics.http_requests, p.connected ? "connected" : "none", p.name, p.battery,
             (unsigned)p.reports, (unsigned)g_metrics.report_hz, (unsigned)g_metrics.max_gap_ms, (unsigned)p.edges,
             (unsigned)g_metrics.edge_to_frame_last_ms, (unsigned)g_metrics.edge_to_frame_max_ms,
             (unsigned)g_metrics.frames);
    metrics_log_heap("periodic");
  }
}

void metrics_start_logger(int period_ms) {
  memset(&g_metrics, 0, sizeof(g_metrics));
  if (xTaskCreatePinnedToCore(logger_task, "metrics", 4096, (void*)(intptr_t)period_ms, 2, NULL, 1) != pdPASS) {
    ESP_LOGE(TAG, "failed to start metrics logger");
    return;
  }
  ESP_LOGI(TAG, "metrics logger started (every %dms)", period_ms);
}

int metrics_health_json(char* buf, size_t len) {
  wifi_ap_record_t ap;
  if (g_metrics.wifi_up && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) g_metrics.rssi = ap.rssi;
  pad_snapshot_t p;
  pad_snapshot_get(&p);
  int n = snprintf(buf, len,
                   "{\"ok\":true,\"spike\":\"s1\",\"uptime_ms\":%lld,"
                   "\"heap_internal\":%u,\"heap_internal_min\":%u,\"heap_dma\":%u,\"heap_psram\":%u,"
                   "\"wifi\":%s,\"ip\":\"%u.%u.%u.%u\",\"rssi\":%d,\"http_requests\":%u,"
                   "\"pad\":{\"connected\":%s,\"name\":\"%s\",\"battery\":%u,\"reports\":%u,\"report_hz\":%u,"
                   "\"max_gap_ms\":%u,\"edges\":%u,\"buttons\":%u,\"dpad\":%u,\"misc\":%u},"
                   "\"edge_to_frame_ms\":{\"last\":%u,\"max\":%u},\"frames\":%u}",
                   esp_timer_get_time() / 1000, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), g_metrics.wifi_up ? "true" : "false",
                   (unsigned)(g_metrics.ip & 0xff), (unsigned)((g_metrics.ip >> 8) & 0xff),
                   (unsigned)((g_metrics.ip >> 16) & 0xff), (unsigned)(g_metrics.ip >> 24), g_metrics.rssi,
                   (unsigned)g_metrics.http_requests, p.connected ? "true" : "false", p.name, p.battery,
                   (unsigned)p.reports, (unsigned)g_metrics.report_hz, (unsigned)g_metrics.max_gap_ms,
                   (unsigned)p.edges, p.buttons, p.dpad, p.misc, (unsigned)g_metrics.edge_to_frame_last_ms,
                   (unsigned)g_metrics.edge_to_frame_max_ms, (unsigned)g_metrics.frames);
  return n < (int)len ? n : (int)len - 1;
}
