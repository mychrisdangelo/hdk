// WiFi station that reconnects forever (exponential backoff, never logs secrets) + mDNS advertisement.
// Runs alongside Bluetooth Classic: BT/WiFi software coexistence needs WiFi modem sleep (WIFI_PS_MIN_MODEM).
#include "net.h"

#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <mdns.h>
#include <stdio.h>
#include <string.h>

#include "core/app.h"

static const char* TAG = "wifi";

#define BACKOFF_MIN_MS 1000
#define BACKOFF_MAX_MS 30000

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static net_info_t s_info;          // guarded by s_mux
static esp_timer_handle_t s_retry;
static uint32_t s_backoff_ms = BACKOFF_MIN_MS;
static esp_netif_t* s_sta;

const char* net_state_name(net_state_t s) {
  switch (s) {
    case NET_OFF: return "off";
    case NET_JOINING: return "joining";
    case NET_UP: return "up";
  }
  return "?";
}

static const char* reason_name(uint8_t r) {
  switch (r) {
    case WIFI_REASON_AUTH_EXPIRE: return "auth expired";
    case WIFI_REASON_AUTH_FAIL: return "auth failed (wrong password?)";
    case WIFI_REASON_ASSOC_LEAVE: return "left";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: return "4-way handshake timeout (wrong password?)";
    case WIFI_REASON_HANDSHAKE_TIMEOUT: return "handshake timeout";
    case WIFI_REASON_NO_AP_FOUND: return "SSID not found";
    case WIFI_REASON_BEACON_TIMEOUT: return "beacon timeout (AP lost)";
    case WIFI_REASON_CONNECTION_FAIL: return "connection failed";
    case WIFI_REASON_ASSOC_EXPIRE: return "assoc expired";
    default: return "other";
  }
}

void net_get_info(net_info_t* out) {
  taskENTER_CRITICAL(&s_mux);
  *out = s_info;
  taskEXIT_CRITICAL(&s_mux);
  if (out->state == NET_UP) {
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) out->rssi = ap.rssi;
  }
}

static void set_state(net_state_t st, const char* ip) {
  taskENTER_CRITICAL(&s_mux);
  net_state_t was = s_info.state;
  s_info.state = st;
  if (ip) {
    strncpy(s_info.ip, ip, sizeof(s_info.ip) - 1);
    s_info.ip[sizeof(s_info.ip) - 1] = 0;
  }
  taskEXIT_CRITICAL(&s_mux);
  if (was != st) ESP_LOGI(TAG, "state %s -> %s", net_state_name(was), net_state_name(st));
}

static void retry_cb(void* arg) {
  (void)arg;
  ESP_LOGI(TAG, "reconnecting (backoff was %ums)", (unsigned)s_backoff_ms);
  esp_err_t e = esp_wifi_connect();
  if (e != ESP_OK) ESP_LOGW(TAG, "esp_wifi_connect: %s", esp_err_to_name(e));
}

static void on_event(void* arg, esp_event_base_t base, int32_t id, void* data) {
  (void)arg;
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    ESP_LOGI(TAG, "station started; connecting");
    set_state(NET_JOINING, "");
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
    ESP_LOGI(TAG, "associated with AP; waiting for DHCP");
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    wifi_event_sta_disconnected_t* e = data;
    taskENTER_CRITICAL(&s_mux);
    s_info.disconnects++;
    s_info.last_reason = e->reason;
    s_info.retry_ms = s_backoff_ms;
    taskEXIT_CRITICAL(&s_mux);
    set_state(NET_JOINING, "");
    ESP_LOGW(TAG, "disconnected: reason %d (%s), rssi %d; retry in %ums", e->reason, reason_name(e->reason), e->rssi,
             (unsigned)s_backoff_ms);
    // Never block the event loop (the spike slept here); a one-shot timer retries.
    esp_timer_stop(s_retry);
    esp_timer_start_once(s_retry, (uint64_t)s_backoff_ms * 1000);
    s_backoff_ms = s_backoff_ms * 2 > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : s_backoff_ms * 2;
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    ip_event_got_ip_t* e = data;
    char ip[16];
    snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
    s_backoff_ms = BACKOFF_MIN_MS;
    taskENTER_CRITICAL(&s_mux);
    s_info.connects++;
    s_info.retry_ms = 0;
    taskEXIT_CRITICAL(&s_mux);
    set_state(NET_UP, ip);
    wifi_ap_record_t ap = {0};
    esp_wifi_sta_get_ap_info(&ap);
    ESP_LOGI(TAG, "got ip: %s (gw " IPSTR ") rssi %d ch %d — http://%s.local/ http://%s/", ip, IP2STR(&e->ip_info.gw),
             ap.rssi, ap.primary, NET_HOSTNAME, ip);
  } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
    ESP_LOGW(TAG, "lost ip");
    set_state(NET_JOINING, "");
  }
}

static void start_mdns(void) {
  esp_err_t e = mdns_init();
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "mdns_init: %s", esp_err_to_name(e));
    return;
  }
  mdns_hostname_set(NET_HOSTNAME);
  mdns_instance_name_set("Claude Tidbyt");
  mdns_txt_item_t txt[] = {{"api", "v1"}, {"version", APP_VERSION}, {"hooks", "/hooks"}};
  e = mdns_service_add("Claude Tidbyt", NET_SERVICE, "_tcp", 80, txt, sizeof(txt) / sizeof(txt[0]));
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "mdns_service_add: %s", esp_err_to_name(e));
    return;
  }
  taskENTER_CRITICAL(&s_mux);
  s_info.mdns = true;
  taskEXIT_CRITICAL(&s_mux);
  ESP_LOGI(TAG, "mDNS: %s.local + %s._tcp port 80", NET_HOSTNAME, NET_SERVICE);
}

int net_start(const char* ssid, const char* password) {
  if (!ssid || !ssid[0]) {
    ESP_LOGW(TAG, "no WiFi SSID baked in (.env TIDBYT_WIFI_SSID) — WiFi off; USB tether only");
    set_state(NET_OFF, "");
    return 1;
  }
  esp_err_t err;
#define CHECK(what, call)                                         \
  if ((err = (call)) != ESP_OK) {                                 \
    ESP_LOGE(TAG, "%s failed: %s", what, esp_err_to_name(err));   \
    return 1;                                                     \
  }
  CHECK("esp_netif_init", esp_netif_init());
  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG, "event loop: %s", esp_err_to_name(err));
    return 1;
  }
  s_sta = esp_netif_create_default_wifi_sta();
  esp_netif_set_hostname(s_sta, NET_HOSTNAME);
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  CHECK("esp_wifi_init", esp_wifi_init(&init));
  const esp_timer_create_args_t ta = {.callback = retry_cb, .name = "wifi_retry"};
  CHECK("retry timer", esp_timer_create(&ta, &s_retry));
  CHECK("wifi handler", esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
  CHECK("ip handler", esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
  wifi_config_t wc = {0};
  strncpy((char*)wc.sta.ssid, ssid, sizeof(wc.sta.ssid) - 1);
  strncpy((char*)wc.sta.password, password ? password : "", sizeof(wc.sta.password) - 1);
  wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;      // strongest AP of a mesh, not the first one heard
  wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  wc.sta.threshold.authmode = password && password[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;  // minimum; WPA2/WPA3 APs qualify
  wc.sta.pmf_cfg.capable = true;
  CHECK("storage", esp_wifi_set_storage(WIFI_STORAGE_RAM));  // creds come from the build, not NVS
  CHECK("mode", esp_wifi_set_mode(WIFI_MODE_STA));
  CHECK("config", esp_wifi_set_config(WIFI_IF_STA, &wc));
  CHECK("start", esp_wifi_start());
  // Required for BT + WiFi coexistence on the ESP32 (WIFI_PS_NONE is refused while BT is on).
  err = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
  if (err != ESP_OK) ESP_LOGW(TAG, "set_ps(min modem): %s", esp_err_to_name(err));
  ESP_LOGI(TAG, "station configured for SSID '%s' (password %s, not logged)", ssid,
           password && password[0] ? "set" : "empty");
  start_mdns();
  return 0;
#undef CHECK
}
