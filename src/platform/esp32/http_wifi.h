// HTTP API over WiFi (esp_http_server): the second transport next to the USB tether. Port 80.
#pragma once
#include <stdint.h>

int http_wifi_start(void);  // 0 on success; registers TRANSPORT_WIFI with the shell

typedef struct {
  uint32_t requests, parked_now, parked_max, hangups, answered, too_large, rejected, send_fail, trimmed_bytes;
} http_wifi_stats_t;
void http_wifi_stats(http_wifi_stats_t* out);  // any task (racy snapshot, for health/logs)
