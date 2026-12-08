// Spike S1 — can a Tidbyt Gen1 run DualSense (BT Classic) + WiFi + HTTP + HUB75 at once?
// Watch: `python3 tools/tb.py monitor --seconds 60` and `curl http://<ip>/api/v1/health`.
#include <btstack_port_esp32.h>
#include <btstack_run_loop.h>
#include <btstack_stdio_esp32.h>
#include <esp_log.h>
#include <nvs_flash.h>
#include <uni.h>

#include "console.h"
#include "metrics.h"
#include "net.h"
#include "pad.h"
#include "render.h"
#include "sdkconfig.h"

#ifndef CONFIG_BLUEPAD32_PLATFORM_CUSTOM
#error "Must use BLUEPAD32_PLATFORM_CUSTOM"
#endif

static const char* TAG = "main";

void app_main(void) {
  ESP_LOGI(TAG, "claude-tidbyt boot (spike-s1: bluepad32 + wifi + http + hub75)");
  metrics_start_logger(5000);
  metrics_log_heap("boot");

  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_LOGW(TAG, "nvs needs erase (%s); erasing", esp_err_to_name(err));
    nvs_flash_erase();
    err = nvs_flash_init();
  }
  ESP_LOGI(TAG, "nvs init: %s", esp_err_to_name(err));

  if (render_start()) ESP_LOGE(TAG, "render failed to start — continuing without display");
  else ESP_LOGI(TAG, "render OK");
  metrics_log_heap("after-display");

  if (net_start(TIDBYT_WIFI_SSID, TIDBYT_WIFI_PASSWORD)) ESP_LOGW(TAG, "network not started");
  else ESP_LOGI(TAG, "network OK");
  metrics_log_heap("after-wifi");

#ifdef CONFIG_ESP_CONSOLE_UART
#ifndef CONFIG_BLUEPAD32_USB_CONSOLE_ENABLE
  btstack_stdio_init();
#endif
#endif
  btstack_init();
  uni_platform_set_custom(pad_get_platform());
  uni_init(0, NULL);
  console_register();  // after uni_init: the REPL exists now
  ESP_LOGI(TAG, "bluepad32 initialised; entering BTstack run loop");
  metrics_log_heap("after-bt");
  btstack_run_loop_execute();  // never returns
}
