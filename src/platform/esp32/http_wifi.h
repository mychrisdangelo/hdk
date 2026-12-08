// HTTP API over WiFi (esp_http_server): the second transport next to the USB tether. Plain HTTP on :80, HTTPS on
// :443 with the Tidbyt's own key (tls_key.h); same API on both.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// 0 on success; registers TRANSPORT_WIFI with the shell. https_only (saved setting) picks the socket split; HTTPS
// itself starts a few seconds later from its own task (first boot: makes the key then).
int http_wifi_start(bool https_only);

typedef struct {
  uint32_t requests, requests_tls, parked_now, parked_max, hangups, answered, too_large, rejected, send_fail, trimmed_bytes;
} http_wifi_stats_t;
void http_wifi_stats(http_wifi_stats_t* out);  // any task (racy snapshot, for health/logs)

// HTTPS facts + stats (racy snapshot, any task). The shell copies them into app->tls (the core owns https_only).
typedef struct {
  bool on, rotating;
  uint16_t port;
  char pin[45];
  uint32_t key_serial, key_gen_ms;
  uint32_t handshakes, handshake_fail, hs_us_last, hs_us_max, hs_us_avg;
  uint32_t sessions_now, sessions_max;
  uint32_t sess_internal_max, sess_psram_max;  // what one TLS session holds (measured at close), worst seen
  uint32_t stack_free_min;                     // HTTPS task stack never went below this (B)
  uint16_t http_sockets, https_sockets;
} http_wifi_tls_t;
void http_wifi_tls_info(http_wifi_tls_t* out);
// A new key (FX_TLS TLS_ROTATE): made on the tls task, saved, HTTPS restarts with it. Returns at once.
void http_wifi_tls_rotate(void);
