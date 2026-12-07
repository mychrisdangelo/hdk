// Claude Tidbyt firmware: a 64x32 couch console for Claude Code, driven by a DualSense.
//   shell.c        app task (owns the core app: sessions, prompts, rendering)
//   tether_uart.c  HTTP API over the USB cable (tools/bridge.py on the Mac)
//   pad.c          DualSense via Bluepad32 / BTstack
#include <btstack_port_esp32.h>
#include <btstack_run_loop.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <nvs_flash.h>
#include <uni.h>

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

  if (shell_start()) ESP_LOGE(TAG, "shell failed to start");
  else ESP_LOGI(TAG, "shell OK");
  heap("after-shell");

  if (tether_uart_start()) ESP_LOGE(TAG, "USB tether failed to start");
  else ESP_LOGI(TAG, "USB tether OK");

  btstack_init();
  uni_platform_set_custom(pad_get_platform());
  uni_init(0, NULL);
  heap("after-bt");
  ESP_LOGI(TAG, "entering BTstack run loop");
  btstack_run_loop_execute();  // never returns
}
