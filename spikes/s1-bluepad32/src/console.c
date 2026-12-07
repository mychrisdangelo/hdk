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

// Frame is sent as small numbered lines so log output from other tasks can interleave safely:
//   SCRBEGIN 64 32 6144 <nchunks>
//   SCR <idx> <base64 of 96 raw bytes>      (x nchunks; each line written in one fwrite)
//   SCREND
// The host validates every chunk (exact length + strict base64) and re-requests if any are missing.
#define CHUNK_RAW 96
static int cmd_screen(int argc, char** argv) {
  (void)argc;
  (void)argv;
  static uint8_t frame[FB_BYTES];
  render_copy_frame(frame);
  const int nchunks = (FB_BYTES + CHUNK_RAW - 1) / CHUNK_RAW;
  char line[200];
  int n = snprintf(line, sizeof(line), "\nSCRBEGIN 64 32 %d %d\n", FB_BYTES, nchunks);
  fwrite(line, 1, n, stdout);
  for (int i = 0; i < nchunks; i++) {
    size_t raw = FB_BYTES - i * CHUNK_RAW < CHUNK_RAW ? FB_BYTES - i * CHUNK_RAW : CHUNK_RAW, olen = 0;
    int head = snprintf(line, sizeof(line), "SCR %d ", i);
    if (mbedtls_base64_encode((unsigned char*)line + head, sizeof(line) - head - 2, &olen, frame + i * CHUNK_RAW, raw)) {
      ESP_LOGE(TAG, "screen: base64 failed on chunk %d", i);
      return 1;
    }
    line[head + olen] = '\n';
    fwrite(line, 1, head + olen + 1, stdout);
    fflush(stdout);
  }
  fwrite("SCREND\n", 1, 7, stdout);
  fflush(stdout);
  ESP_LOGI(TAG, "screen dumped (%d bytes in %d chunks)", FB_BYTES, nchunks);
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
