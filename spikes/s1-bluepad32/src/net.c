#include "net.h"

#include <esp_event.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <string.h>

#include "metrics.h"
#include "render.h"

static const char* TAG = "net";

static void on_wifi(void* arg, esp_event_base_t base, int32_t id, void* data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    ESP_LOGI(TAG, "wifi started, connecting");
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    wifi_event_sta_disconnected_t* e = data;
    g_metrics.wifi_up = false;
    g_metrics.ip = 0;
    ESP_LOGW(TAG, "wifi disconnected (reason %d), retrying in 1s", e->reason);
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_wifi_connect();
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    ip_event_got_ip_t* e = data;
    g_metrics.ip = e->ip_info.ip.addr;
    g_metrics.wifi_up = true;
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) g_metrics.rssi = ap.rssi;
    ESP_LOGI(TAG, "got ip: " IPSTR " rssi=%d", IP2STR(&e->ip_info.ip), g_metrics.rssi);
  }
}

static esp_err_t health_get(httpd_req_t* req) {
  g_metrics.http_requests++;
  g_metrics.last_http_us = esp_timer_get_time();
  char buf[640];
  int n = metrics_health_json(buf, sizeof(buf));
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, buf, n);
}

static esp_err_t screen_get(httpd_req_t* req) {
  g_metrics.http_requests++;
  g_metrics.last_http_us = esp_timer_get_time();
  static const char hdr[] = "P6\n64 32\n255\n";
  uint8_t* buf = heap_caps_malloc(sizeof(hdr) - 1 + 64 * 32 * 3, MALLOC_CAP_SPIRAM);
  if (!buf) {
    ESP_LOGE(TAG, "screen: out of memory");
    return httpd_resp_send_500(req);
  }
  memcpy(buf, hdr, sizeof(hdr) - 1);
  render_copy_frame(buf + sizeof(hdr) - 1);
  httpd_resp_set_type(req, "image/x-portable-pixmap");
  esp_err_t err = httpd_resp_send(req, (const char*)buf, sizeof(hdr) - 1 + 64 * 32 * 3);
  free(buf);
  ESP_LOGI(TAG, "screen.ppm served (%s)", esp_err_to_name(err));
  return err;
}

static esp_err_t http_start(void) {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.core_id = 0;
  httpd_handle_t h = NULL;
  esp_err_t err = httpd_start(&h, &cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
    return err;
  }
  const httpd_uri_t health = {.uri = "/api/v1/health", .method = HTTP_GET, .handler = health_get};
  httpd_register_uri_handler(h, &health);
  const httpd_uri_t screen = {.uri = "/api/v1/screen.ppm", .method = HTTP_GET, .handler = screen_get};
  httpd_register_uri_handler(h, &screen);
  ESP_LOGI(TAG, "http server listening on :%d (GET /api/v1/health, /api/v1/screen.ppm)", cfg.server_port);
  return ESP_OK;
}

int net_start(const char* ssid, const char* password) {
  if (!ssid || !ssid[0]) {
    ESP_LOGW(TAG, "no WiFi SSID compiled in (.env TIDBYT_WIFI_SSID) — skipping WiFi/HTTP");
    return 1;
  }
  esp_err_t err;
  if ((err = esp_netif_init()) != ESP_OK) { ESP_LOGE(TAG, "netif init: %s", esp_err_to_name(err)); return 1; }
  if ((err = esp_event_loop_create_default()) != ESP_OK) { ESP_LOGE(TAG, "event loop: %s", esp_err_to_name(err)); return 1; }
  esp_netif_t* sta = esp_netif_create_default_wifi_sta();
  esp_netif_set_hostname(sta, "claude-tidbyt");
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  if ((err = esp_wifi_init(&init)) != ESP_OK) { ESP_LOGE(TAG, "wifi init: %s", esp_err_to_name(err)); return 1; }
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
  esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL);
  wifi_config_t wc = {0};
  strncpy((char*)wc.sta.ssid, ssid, sizeof(wc.sta.ssid) - 1);
  strncpy((char*)wc.sta.password, password ? password : "", sizeof(wc.sta.password) - 1);
  esp_wifi_set_mode(WIFI_MODE_STA);
  esp_wifi_set_config(WIFI_IF_STA, &wc);
  // BT + WiFi coexistence requires WiFi modem sleep to be enabled (default MIN_MODEM).
  esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
  if ((err = esp_wifi_start()) != ESP_OK) { ESP_LOGE(TAG, "wifi start: %s", esp_err_to_name(err)); return 1; }
  ESP_LOGI(TAG, "wifi station configured for SSID '%s' (password not logged)", ssid);
  return http_start() == ESP_OK ? 0 : 1;
}
