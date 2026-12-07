// WiFi station + mDNS + the setup network (§4c). Credentials: saved in NVS by the setup page (only after a join
// works), else baked in from .env; never logged. Reconnects forever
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
  // setup network (§4c): the Tidbyt's own WPA2 network; the password is shown on its screen
  bool setup;
  char setup_ssid[33], setup_pass[12], setup_ip[16];
  char saved_ssid[33];     // network we'd join (NVS, else baked); "" = none
  char join_state[12];     // "" | "joining" | "ok" | "failed"
  char join_ssid[33];
} net_info_t;

#define NET_SCAN_MAX 12
typedef struct {
  int n;
  char ssid[NET_SCAN_MAX][33];
  int8_t rssi[NET_SCAN_MAX];
  bool secure[NET_SCAN_MAX];
} net_scan_t;

// Starts WiFi + mDNS + uses NVS creds, else the baked ones; with neither, turns the setup network on.
// Returns 0 if WiFi started; 1 if init failed (logged).
int net_start(const char* baked_ssid, const char* baked_password);
void net_setup(bool on);                                // setup network on/off (scans for networks when on)
void net_join(const char* ssid, const char* password);  // try a network; saved to NVS only if it works
void net_get_scan(net_scan_t* out);
uint32_t net_setup_ip4(void);                           // setup network's IPv4 (network order) while on, else 0
void net_get_info(net_info_t* out);  // any task
const char* net_state_name(net_state_t s);  // "off" / "joining" / "up"
