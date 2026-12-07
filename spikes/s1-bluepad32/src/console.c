#include "console.h"

#include <esp_console.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <mbedtls/base64.h>
#include <stdio.h>
#include <string.h>

#include "metrics.h"
#include "render.h"

static const char* TAG = "console";
#define FB_BYTES (64 * 32 * 3)

static int cmd_screen(int argc, char** argv) {
  (void)argc;
  (void)argv;
  static uint8_t frame[FB_BYTES];
  render_copy_frame(frame);
  size_t cap = 4 * ((FB_BYTES + 2) / 3) + 64, olen = 0;
  char* line = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
  if (!line) {
    ESP_LOGE(TAG, "screen: out of memory");
    return 1;
  }
  int head = snprintf(line, cap, "\nSCREEN 64 32 %d ", FB_BYTES);
  if (mbedtls_base64_encode((unsigned char*)line + head, cap - head - 2, &olen, frame, FB_BYTES) != 0) {
    ESP_LOGE(TAG, "screen: base64 failed");
    free(line);
    return 1;
  }
  line[head + olen] = '\n';
  fwrite(line, 1, head + olen + 1, stdout);  // one write => not interleaved with other log lines
  fflush(stdout);
  free(line);
  ESP_LOGI(TAG, "screen dumped (%d bytes raw, %u b64)", FB_BYTES, (unsigned)olen);
  return 0;
}

static int cmd_health(int argc, char** argv) {
  (void)argc;
  (void)argv;
  char buf[700] = "\nHEALTH ";
  int n = metrics_health_json(buf + 8, sizeof(buf) - 10);
  buf[8 + n] = '\n';
  fwrite(buf, 1, 8 + n + 1, stdout);
  fflush(stdout);
  return 0;
}

void console_register(void) {
  const esp_console_cmd_t screen = {.command = "screen", .help = "Dump the 64x32 framebuffer (base64 RGB888)", .func = &cmd_screen};
  const esp_console_cmd_t health = {.command = "health", .help = "Print health JSON", .func = &cmd_health};
  esp_err_t e1 = esp_console_cmd_register(&screen), e2 = esp_console_cmd_register(&health);
  if (e1 != ESP_OK || e2 != ESP_OK) ESP_LOGE(TAG, "register failed: screen=%s health=%s", esp_err_to_name(e1), esp_err_to_name(e2));
  else ESP_LOGI(TAG, "serial commands registered: screen, health");
}
