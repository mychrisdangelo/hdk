// USB tether on UART0. The same UART carries ESP-IDF logs, so:
//  * we install the UART driver and route stdio through it (one TX path for logs and frames);
//  * every frame line is written with a single uart_write_bytes call (atomic under the driver's TX
//    lock), so log lines can only land *between* our lines, never inside them; CRCs catch anything else;
//  * replies are encoded on a dedicated TX task so a large answer (screen.ppm ≈ 0.7s at 115200, 0.09s at 921600) never
//    stalls rendering or the app.
#include "tether_uart.h"

#include <driver/uart.h>
#include <driver/uart_vfs.h>
#include <esp_log.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/tether.h"
#include "shell.h"

static const char* TAG = "tether";

#define UART UART_NUM_0
#define RX_BUF 8192
#define TX_BUF 8192
#define MAX_MSG (64 * 1024)  // the bridge trims hooks to a few KB; this bounds a hostile/garbled sender

typedef struct {
  uint32_t tag;
  char* msg;  // "STATUS CTYPE\n" + body, malloc'd
  size_t len;
} tx_item_t;

static QueueHandle_t s_txq;
static tether_stats_t s_stats;
static uint32_t s_boot_id;
static tether_rx_t s_rx;

void tether_uart_stats(tether_stats_t* out) { *out = s_stats; }

// Bulk answers (screen.ppm ≈ 8 KB of lines) must never fill the TX ring: the shell task logs through the same
// driver, and a log write into a full ring blocks until it drains (≈0.7 s at 115200) — a frozen frame on the
// panel. So the TX task leaves TX_HEADROOM free for log lines, waiting a tick at a time (measured 2026-12-06:
// 32% late frames with the page's live mirror open over USB, 0.7% without).
#define TX_HEADROOM 2048
static uint32_t s_tx_waits;

static void emit(void* ctx, const char* line, size_t len) {
  if (ctx) {  // from the TX task: bulk; keep room for logs
    size_t free_b = 0;
    while (uart_get_tx_buffer_free_size(UART, &free_b) == ESP_OK && free_b < len + TX_HEADROOM) {
      s_tx_waits++;
      vTaskDelay(1);
    }
  }
  // One driver call per line: uart_write_bytes holds the TX lock for the whole call, so log output
  // (which also goes through the driver after uart_vfs_dev_use_driver) lands between lines, not inside.
  uart_write_bytes(UART, line, len);
  s_stats.tx_lines++;
}

static void send_line(const char* fmt, uint32_t a, const char* b) {
  char l[96];
  int n = b ? snprintf(l, sizeof(l), fmt, (unsigned)a, b) : snprintf(l, sizeof(l), fmt, (unsigned)a);
  emit(NULL, l, (size_t)n);
}

static void say_hello(void) { send_line("\n" TETHER_MAGIC "HELLO 1 %08x\n", s_boot_id, NULL); }

// shell → us: an answer for `tag`. Takes ownership of body.
static void on_reply(uint32_t tag, int status, const char* ctype, char* body, size_t len) {
  char head[80];
  int h = snprintf(head, sizeof(head), "%d %s\n", status, ctype);
  tx_item_t it = {.tag = tag, .len = (size_t)h + len, .msg = malloc((size_t)h + len)};
  if (!it.msg) {
    ESP_LOGE(TAG, "no memory for %u-byte answer to tag %u", (unsigned)it.len, (unsigned)tag);
    send_line(TETHER_MAGIC "E %u %s\n", tag, "out of memory");
    free(body);
    return;
  }
  memcpy(it.msg, head, (size_t)h);
  if (len) memcpy(it.msg + h, body, len);
  free(body);
  if (xQueueSend(s_txq, &it, pdMS_TO_TICKS(100)) != pdTRUE) {
    ESP_LOGE(TAG, "tx queue full; dropping answer to tag %u", (unsigned)tag);
    s_stats.dropped++;
    free(it.msg);
  }
}

static void tx_task(void* arg) {
  (void)arg;
  tx_item_t it;
  for (;;) {
    if (xQueueReceive(s_txq, &it, portMAX_DELAY) != pdTRUE) continue;
    uint32_t waits0 = s_tx_waits;
    int lines = tether_encode('A', it.tag, it.msg, it.len, emit, (void*)1);
    s_stats.tx_answers++;
    ESP_LOGI(TAG, "answered tag %u (%u bytes, %d lines, paced %u ticks for log headroom)", (unsigned)it.tag,
             (unsigned)it.len, lines, (unsigned)(s_tx_waits - waits0));
    free(it.msg);
  }
}

static void on_line(const char* line, size_t len) {
  tether_ev_t ev = tether_rx_line(&s_rx, line, len, (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS));
  switch (ev.kind) {
    case TEV_MSG: {
      if (ev.msg_kind != 'Q') {
        free(ev.data);
        return;
      }
      shell_req_t r = {.block = ev.data};
      char *method, *path, *host, *token;
      int off = tether_req_split((char*)ev.data, ev.len, &method, &path, &host, &token);
      if (off < 0) {
        ESP_LOGW(TAG, "tag %u: malformed request header", (unsigned)ev.tag);
        send_line(TETHER_MAGIC "E %u %s\n", ev.tag, "bad request");
        free(ev.data);
        return;
      }
      r.relayed = tether_req_relayed(&method);
      if (r.relayed) ESP_LOGW(TAG, "tag %u: relayed by the bridge from another machine: untrusted (token needed)", (unsigned)ev.tag);
      r.method = method;
      r.path = path;
      r.host = host;
      r.token = token;
      r.body = (char*)ev.data + off;
      r.body_len = ev.len - (size_t)off;
      s_stats.rx_requests++;
      ESP_LOGI(TAG, "tag %u: %s %s (%u bytes)", (unsigned)ev.tag, method, path, (unsigned)r.body_len);
      if (!shell_post_request(TRANSPORT_USB, ev.tag, &r)) {
        send_line(TETHER_MAGIC "E %u %s\n", ev.tag, "busy");
        free(ev.data);
      }
      return;
    }
    case TEV_CLOSE:
      ESP_LOGI(TAG, "tag %u: client gone", (unsigned)ev.tag);
      shell_post_closed(TRANSPORT_USB, ev.tag);
      return;
    case TEV_RESET:
      ESP_LOGI(TAG, "bridge (re)connected: reset");
      shell_post_reset(TRANSPORT_USB);
      say_hello();
      return;
    case TEV_BAD:
      s_stats.rx_bad++;
      ESP_LOGW(TAG, "bad tether line (tag %u): %s", (unsigned)ev.tag, ev.text);
      if (ev.tag) send_line(TETHER_MAGIC "E %u %s\n", ev.tag, ev.text);
      return;
    default:
      return;
  }
}

static void rx_task(void* arg) {
  (void)arg;
  static char line[TETHER_LINE_MAX + 64];
  size_t n = 0;
  bool overflow = false;
  uint8_t buf[256];
  for (;;) {
    int got = uart_read_bytes(UART, buf, sizeof(buf), pdMS_TO_TICKS(20));
    for (int i = 0; i < got; i++) {
      char c = (char)buf[i];
      if (c == '\n') {
        if (!overflow) on_line(line, n);
        n = 0;
        overflow = false;
      } else if (n < sizeof(line)) {
        line[n++] = c;
      } else if (!overflow) {
        overflow = true;
        s_stats.rx_bad++;
        ESP_LOGW(TAG, "rx line longer than %u bytes; discarded", (unsigned)sizeof(line));
      }
    }
  }
}

int tether_uart_start(void) {
  s_boot_id = esp_random();
  tether_rx_init(&s_rx, MAX_MSG);
  esp_err_t e = uart_driver_install(UART, RX_BUF, TX_BUF, 0, NULL, 0);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "uart_driver_install: %s", esp_err_to_name(e));
    return 1;
  }
  uart_vfs_dev_use_driver(UART);  // logs + frames share the driver's TX path
  s_txq = xQueueCreate(16, sizeof(tx_item_t));
  shell_register_transport(TRANSPORT_USB, on_reply);
  if (!s_txq || xTaskCreatePinnedToCore(rx_task, "tether_rx", 4096, NULL, 6, NULL, 0) != pdPASS ||
      xTaskCreatePinnedToCore(tx_task, "tether_tx", 4096, NULL, 4, NULL, 0) != pdPASS) {
    ESP_LOGE(TAG, "failed to start tether tasks");
    return 1;
  }
  ESP_LOGI(TAG, "USB tether up on UART0 @%d (boot id %08x)", CONFIG_ESP_CONSOLE_UART_BAUDRATE, (unsigned)s_boot_id);
  say_hello();
  return 0;
}
