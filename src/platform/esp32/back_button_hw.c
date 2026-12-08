#include "back_button_hw.h"

#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>

#include "core/back_button.h"
#include "net.h"
#include "pad.h"

static const char* TAG = "backbtn";

#define NS "ctreset"
#define APPLY_AFTER_MS 3000u  // boot answers show once Bluetooth and WiFi are up
#ifndef TIDBYT_GEN2
// Gen1: community-reported back button on GPIO15, active low (discuss.tidbyt.com "My custom firmware journey").
// Not yet confirmed on our units: the detector ignores a line that never reads released, and logs every press.
#define BACK_GPIO GPIO_NUM_15
#endif

static rb_boot_t s_boot;
static bool s_gpio_known, s_count_saved_zero, s_armed_saved, s_applied, s_wiped;
static rb_action_t s_boot_action = RB_NONE;
static uint32_t s_confirm_seen_at;
static uint32_t s_presses_saved;

static uint32_t uptime_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static uint8_t get_u8(nvs_handle_t h, const char* k) {
  uint8_t v = 0;
  nvs_get_u8(h, k, &v);
  return v;
}

static void put_u8(const char* k, uint8_t v) {
  nvs_handle_t h;
  esp_err_t e = nvs_open(NS, NVS_READWRITE, &h);
  if (e == ESP_OK) {
    e = nvs_set_u8(h, k, v);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) ESP_LOGI(TAG, "saved %s=%u", k, v);
  else ESP_LOGE(TAG, "saving %s=%u FAILED: %s", k, v, esp_err_to_name(e));
}

static void erase_ns(const char* ns) {
  nvs_handle_t h;
  esp_err_t e = nvs_open(ns, NVS_READWRITE, &h);
  if (e == ESP_OK) {
    e = nvs_erase_all(h);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) ESP_LOGI(TAG, "reset: NVS \"%s\" erased", ns);
  else ESP_LOGE(TAG, "reset: erasing NVS \"%s\" FAILED: %s", ns, esp_err_to_name(e));
}

// WiFi, computers, controller bonds + layouts, the HTTPS key + HTTPS ONLY. Kept: the panel colour order ("ctdisp"), this namespace's gpio flag.
static void wipe(void) {
  ESP_LOGW(TAG, "RESET EVERYTHING: wiping WiFi, approved computers, controllers (colour order kept)");
  net_wipe_saved();
  erase_ns("ctauth");
  erase_ns("ctpad");
  erase_ns("cttls");  // the HTTPS key (a new one is made: every computer re-pairs anyway) and HTTPS ONLY
  pad_forget_all();  // Bluetooth bonds: applied as soon as Bluetooth is up
  s_wiped = true;
}

static const char* reason_name(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "power-on/EN";
    case ESP_RST_EXT: return "external";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    default: return "other";
  }
}

void backbtn_boot(void) {
  esp_reset_reason_t r = esp_reset_reason();
  // On the ESP32 the EN pin reads as POWERON (the RTC domain resets with it): EN and plugging in look alike.
  bool counts = r == ESP_RST_POWERON || r == ESP_RST_EXT;
  nvs_handle_t h;
  uint8_t wipe_flag = 0;
  bool was_armed = false;
  if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
    s_boot.count = get_u8(h, "count");
    s_boot.armed = get_u8(h, "armed");
    was_armed = s_boot.armed;
    s_gpio_known = get_u8(h, "gpio");
    wipe_flag = get_u8(h, "wipe");
    nvs_close(h);
  }
  ESP_LOGI(TAG, "boot: reason %s; quick restarts so far %u%s%s%s", reason_name(r), (unsigned)s_boot.count,
           s_boot.armed ? ", RESET EVERYTHING? was armed" : "", s_gpio_known ? ", button is a GPIO here" : "",
           wipe_flag ? ", wipe requested" : "");
  if (wipe_flag) {  // RESET EVERYTHING confirmed with a press or the controller; we restarted into it
    put_u8("wipe", 0);
    wipe();
    s_boot = (rb_boot_t){0};
    s_boot_action = RB_RESET_ALL;
  } else {
    s_boot_action = rb_on_boot(&s_boot, counts, s_gpio_known);
    if (s_boot_action == RB_RESET_ALL) wipe();
  }
  put_u8("count", s_boot.count);
  if (was_armed) put_u8("armed", 0);  // used up (yes) or dropped (anything else): never carried to a later boot
  s_boot.armed = false;
  s_count_saved_zero = s_boot.count == 0;
  ESP_LOGI(TAG, "boot: back button says %s", s_wiped ? "reset done" : rb_action_name(s_boot_action));
#ifdef BACK_GPIO
  gpio_config_t io = {.pin_bit_mask = 1ULL << BACK_GPIO, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
  esp_err_t e = gpio_config(&io);
  if (e == ESP_OK) ESP_LOGI(TAG, "GPIO%d input (pull-up) for the back button; level now %d", BACK_GPIO, gpio_get_level(BACK_GPIO));
  else ESP_LOGE(TAG, "GPIO%d config FAILED: %s", BACK_GPIO, esp_err_to_name(e));
#endif
}

void backbtn_loop(app_t* app, uint32_t now, fx_list_t* fx) {
  uint32_t up = uptime_ms();
#ifdef BACK_GPIO
  app_back_button_sample(app, gpio_get_level(BACK_GPIO) == 0, now, fx);
  if (app->rst.gpio.presses && !s_presses_saved) {  // first real press: this unit's button is a GPIO
    s_presses_saved = app->rst.gpio.presses;
    if (!s_gpio_known) {
      s_gpio_known = true;
      put_u8("gpio", 1);
      ESP_LOGI(TAG, "back button seen on GPIO%d: restart counting off for this unit", BACK_GPIO);
    }
  }
#endif
  if (!s_count_saved_zero && up >= RB_SETTLE_MS) {  // up long enough: the next restart starts a new count
    put_u8("count", 0);
    s_count_saved_zero = true;
  }
  if (!s_applied && up >= APPLY_AFTER_MS) {
    s_applied = true;
    if (s_wiped) app_reset_done(app, now);
    else if (s_boot_action != RB_NONE) app_back_button(app, s_boot_action, now, fx);
  }
  // Yes-by-restart: armed only after the question has been readable RB_ARM_AFTER_MS (a reset loop never wipes).
  bool asking = app_reset_confirming(app, now) && !s_gpio_known;
  if (asking && !s_confirm_seen_at) s_confirm_seen_at = now | 1;
  if (asking && !s_armed_saved && now - s_confirm_seen_at >= RB_ARM_AFTER_MS) {
    put_u8("armed", 1);
    s_armed_saved = true;
    ESP_LOGW(TAG, "RESET EVERYTHING? armed: a restart now confirms");
  }
  if (!asking) {
    s_confirm_seen_at = 0;
    if (s_armed_saved) {
      put_u8("armed", 0);
      s_armed_saved = false;
      ESP_LOGI(TAG, "RESET EVERYTHING? gone: disarmed");
    }
  }
}

void backbtn_reset_all(void) {
  put_u8("wipe", 1);
  ESP_LOGW(TAG, "RESET EVERYTHING: restarting into the wipe");
  vTaskDelay(pdMS_TO_TICKS(200));  // let the log line out
  esp_restart();
}
