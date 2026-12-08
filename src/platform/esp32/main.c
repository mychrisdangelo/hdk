// Claude Tidbyt firmware: a 64x32 couch console for Claude Code, driven by a DualSense.
//   shell.c        app task (owns the core app: sessions, prompts, rendering)
//   tether_uart.c  HTTP API over the USB cable (tools/bridge.py on the Mac) — trusted
//   net.c          WiFi station + mDNS claude-tidbyt.local (creds baked in from .env by tools/tb.py)
//   http_wifi.c    HTTP API over WiFi (esp_http_server, port 80) — needs X-Tidbyt-Token
//   pad.c          DualSense via Bluepad32 / BTstack
#include <btstack_port_esp32.h>
#include <btstack_run_loop.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>
#include <stdio.h>
#include <string.h>
#include <nvs_flash.h>
#include <uni.h>

#include "http_wifi.h"
#include "tls_key.h"
#include "net.h"
#include "pad.h"
#include "sdkconfig.h"
#include "shell.h"
#include "tether_uart.h"

#ifndef CONFIG_BLUEPAD32_PLATFORM_CUSTOM
#error "Must use BLUEPAD32_PLATFORM_CUSTOM"
#endif
#ifdef CONFIG_BLUEPAD32_USB_CONSOLE_ENABLE
#error "Bluepad32's console would read UART0, which is the USB tether: set CONFIG_BLUEPAD32_USB_CONSOLE_ENABLE=n"
#endif

// Baked in by extra_scripts/pre.py from .env / tools/tb.py (empty when unset). Never logged.
#ifndef TIDBYT_WIFI_SSID
#define TIDBYT_WIFI_SSID ""
#endif
#ifndef TIDBYT_WIFI_PASSWORD
#define TIDBYT_WIFI_PASSWORD ""
#endif
#ifndef TIDBYT_TOKEN
#define TIDBYT_TOKEN ""
#endif

static const char* TAG = "main";

static void heap(const char* where) {
  ESP_LOGI(TAG, "heap @%s: internal %u (min %u), psram %u", where,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

void app_main(void) {
  ESP_LOGI(TAG, "claude-tidbyt boot");
  heap("boot");
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_LOGW(TAG, "nvs needs erase (%s); erasing", esp_err_to_name(err));
    nvs_flash_erase();
    err = nvs_flash_init();
  }
  ESP_LOGI(TAG, "nvs: %s", esp_err_to_name(err));

  const bool wifi = true;  // always: with no network saved or baked in, it starts the setup network (§4c)
  static char token[48];
  snprintf(token, sizeof(token), "%s", TIDBYT_TOKEN);
  if (!token[0]) {
    // Never serve an open API on the LAN: a random token nobody knows locks WiFi to /api/v1/health.
    for (int i = 0; i < 32; i++) token[i] = "0123456789abcdef"[esp_random() & 15];
    token[32] = 0;
    ESP_LOGW(TAG, "no TIDBYT_TOKEN baked in: WiFi API LOCKED (health only). Flash with `tb.py flash` (it bakes one).");
  }
  ESP_LOGI(TAG, "build: wifi baked in: %s, token %s", TIDBYT_WIFI_SSID[0] ? "yes" : "no (NVS or setup page)", TIDBYT_TOKEN[0] ? "baked in" : "none");

  if (shell_start(token, wifi ? "usb+wifi" : "usb")) ESP_LOGE(TAG, "shell failed to start");
  else ESP_LOGI(TAG, "shell OK");
  heap("after-shell");

  if (tether_uart_start()) ESP_LOGE(TAG, "USB tether failed to start");
  else ESP_LOGI(TAG, "USB tether OK");

  if (wifi) {
    if (net_start(TIDBYT_WIFI_SSID, TIDBYT_WIFI_PASSWORD)) ESP_LOGE(TAG, "WiFi failed to start");
    else ESP_LOGI(TAG, "WiFi starting");
    heap("after-wifi");
    if (http_wifi_start(tls_only_load())) ESP_LOGE(TAG, "HTTP server failed to start");
    else ESP_LOGI(TAG, "HTTP server OK");
    heap("after-http");
  }

  btstack_init();
  uni_platform_set_custom(pad_get_platform());
  uni_init(0, NULL);
  heap("after-bt");
  ESP_LOGI(TAG, "entering BTstack run loop");
  btstack_run_loop_execute();  // never returns
}
