// WiFi station + mDNS. Credentials are baked in at build time from .env (never logged). Reconnects forever
// with exponential backoff; the shell polls net_get_info() to show the IP and report it in /api/v1/health.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define NET_HOSTNAME "claude-tidbyt"  // → claude-tidbyt.local
#define NET_SERVICE "_claude-tidbyt"  // mDNS service _claude-tidbyt._tcp

typedef enum { NET_OFF, NET_JOINING, NET_UP } net_state_t;

typedef struct {
  net_state_t state;
  char ip[16];             // dotted quad while NET_UP
  int8_t rssi;             // dBm, refreshed while up
  uint32_t connects, disconnects;
  uint8_t last_reason;     // last wifi_err_reason_t
  uint32_t retry_ms;       // current backoff
  bool mdns;               // mDNS responder running
} net_info_t;

// Starts WiFi (STA) + mDNS. Returns 0 if WiFi was started; 1 if there is no SSID or init failed (logged).
int net_start(const char* ssid, const char* password);
void net_get_info(net_info_t* out);  // any task
const char* net_state_name(net_state_t s);  // "off" / "joining" / "up"
