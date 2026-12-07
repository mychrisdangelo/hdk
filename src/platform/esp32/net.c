// WiFi station that reconnects forever (exponential backoff, never logs secrets) + mDNS advertisement.
// Runs alongside Bluetooth Classic: BT/WiFi software coexistence needs WiFi modem sleep (WIFI_PS_MIN_MODEM).
#include "net.h"

#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <mdns.h>
#include <nvs.h>
#include <stdio.h>
#include <stdlib.h>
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
static esp_netif_t* s_ap;
static esp_timer_handle_t s_close;  // closes the setup network a few seconds after a successful join
static net_scan_t s_scan;           // guarded by s_mux
// join attempt (shell task + event task); the password lives here only until it works or fails, then wiped
static char s_join_pass[65];
static int s_join_fails;
static bool s_have_creds;           // a network to (re)connect to
static char s_saved_pass[65];       // current network's password (RAM only, never logged)

#define NVS_NS "ctwifi"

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

static void set_join(const char* state) {
  taskENTER_CRITICAL(&s_mux);
  snprintf(s_info.join_state, sizeof(s_info.join_state), "%s", state);
  taskEXIT_CRITICAL(&s_mux);
}

static void sta_config(const char* ssid, const char* password) {
  wifi_config_t wc = {0};
  strncpy((char*)wc.sta.ssid, ssid, sizeof(wc.sta.ssid) - 1);
  strncpy((char*)wc.sta.password, password ? password : "", sizeof(wc.sta.password) - 1);
  wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;      // strongest AP of a mesh, not the first one heard
  wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  wc.sta.threshold.authmode = password && password[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;  // minimum; WPA2/WPA3 qualify
  wc.sta.pmf_cfg.capable = true;
  esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &wc);
  if (e != ESP_OK) ESP_LOGE(TAG, "sta config: %s", esp_err_to_name(e));
  memset(&wc, 0, sizeof(wc));
}

static void save_creds(const char* ssid, const char* pass) {
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (e == ESP_OK) {
    e = nvs_set_str(h, "ssid", ssid);
    if (e == ESP_OK) e = nvs_set_str(h, "pass", pass);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) ESP_LOGI(TAG, "saved WiFi '%s' to NVS (password not logged)", ssid);
  else ESP_LOGE(TAG, "saving WiFi to NVS failed: %s", esp_err_to_name(e));
}

static bool load_creds(char* ssid, size_t sn, char* pass, size_t pn) {
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
  bool ok = nvs_get_str(h, "ssid", ssid, &sn) == ESP_OK && nvs_get_str(h, "pass", pass, &pn) == ESP_OK && ssid[0];
  nvs_close(h);
  return ok;
}

static void join_ok(void) {
  ESP_LOGI(TAG, "join '%s' OK", s_info.join_ssid);
  save_creds(s_info.join_ssid, s_join_pass);
  snprintf(s_saved_pass, sizeof(s_saved_pass), "%s", s_join_pass);
  memset(s_join_pass, 0, sizeof(s_join_pass));
  s_have_creds = true;
  taskENTER_CRITICAL(&s_mux);
  snprintf(s_info.saved_ssid, sizeof(s_info.saved_ssid), "%s", s_info.join_ssid);
  taskEXIT_CRITICAL(&s_mux);
  set_join("ok");
  esp_timer_stop(s_close);
  esp_timer_start_once(s_close, 6000 * 1000);  // let the setup page see "ok" before its network goes away
}

static void join_failed(void) {
  memset(s_join_pass, 0, sizeof(s_join_pass));
  set_join("failed");
  esp_timer_stop(s_retry);
  if (s_have_creds) {  // back to the network we had
    ESP_LOGI(TAG, "back to saved network '%s'", s_info.saved_ssid);
    sta_config(s_info.saved_ssid, s_saved_pass);
    s_backoff_ms = BACKOFF_MIN_MS;
    esp_timer_start_once(s_retry, 1000 * 1000);
  } else {
    sta_config("", "");
  }
  set_state(s_have_creds ? NET_JOINING : NET_OFF, "");
}

static void scan_done(void) {
  uint16_t n = 0;
  esp_wifi_scan_get_ap_num(&n);
  if (n > 30) n = 30;
  wifi_ap_record_t* recs = n ? calloc(n, sizeof(*recs)) : NULL;
  if (n && !recs) {
    ESP_LOGE(TAG, "scan: out of memory");
    esp_wifi_clear_ap_list();
    return;
  }
  if (recs && esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) n = 0;
  static net_scan_t sc;  // not on the stack: this runs on the small sys_evt task
  memset(&sc, 0, sizeof(sc));
  for (int i = 0; i < n; i++) {  // strongest first already; drop hidden + duplicates (mesh nodes)
    const char* ss = (const char*)recs[i].ssid;
    if (!ss[0]) continue;
    bool dup = false;
    for (int k = 0; k < sc.n && !dup; k++) dup = !strcmp(sc.ssid[k], ss);
    if (dup || sc.n >= NET_SCAN_MAX) continue;
    snprintf(sc.ssid[sc.n], sizeof(sc.ssid[0]), "%s", ss);
    sc.rssi[sc.n] = recs[i].rssi;
    sc.secure[sc.n] = recs[i].authmode != WIFI_AUTH_OPEN;
    sc.n++;
  }
  free(recs);
  taskENTER_CRITICAL(&s_mux);
  s_scan = sc;
  taskEXIT_CRITICAL(&s_mux);
  ESP_LOGI(TAG, "scan: %d network(s) (%u heard)", sc.n, (unsigned)n);
}

static void close_cb(void* arg) {
  (void)arg;
  ESP_LOGI(TAG, "%s: closing the setup network", strcmp(s_info.join_state, "ok") ? "10 minutes up" : "joined");
  net_setup(false);
}

static void on_event(void* arg, esp_event_base_t base, int32_t id, void* data) {
  (void)arg;
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    if (s_have_creds) {
      ESP_LOGI(TAG, "station started; connecting");
      set_state(NET_JOINING, "");
      esp_wifi_connect();
    } else {
      ESP_LOGI(TAG, "station started; no network saved yet (setup network)");
    }
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
    ESP_LOGI(TAG, "associated with AP; waiting for DHCP");
    // A link-local IPv6 address, so mDNS can answer the AAAA half of a lookup: Macs ask for v4 + v6 and,
    // with no v6 answer, wait 5 s before using the v4 one (curl/Claude Code to claude-tidbyt.local took 5 s).
    esp_err_t e6 = esp_netif_create_ip6_linklocal(s_sta);
    if (e6 == ESP_OK) ESP_LOGI(TAG, "ipv6 link-local requested (fast .local lookups)");
    else ESP_LOGW(TAG, "ipv6 link-local failed: %s (.local lookups may take 5 s)", esp_err_to_name(e6));
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    wifi_event_sta_disconnected_t* e = data;
    taskENTER_CRITICAL(&s_mux);
    s_info.disconnects++;
    s_info.last_reason = e->reason;
    s_info.retry_ms = s_backoff_ms;
    taskEXIT_CRITICAL(&s_mux);
    bool joining = !strcmp(s_info.join_state, "joining");
    if (joining && e->reason != WIFI_REASON_ASSOC_LEAVE && ++s_join_fails >= 3) {
      ESP_LOGW(TAG, "join '%s' FAILED after %d tries: reason %d (%s)", s_info.join_ssid, s_join_fails, e->reason,
               reason_name(e->reason));
      join_failed();
      return;
    }
    if (joining) {  // quick retries while trying a new network
      esp_timer_stop(s_retry);
      esp_timer_start_once(s_retry, 1500 * 1000);
      ESP_LOGW(TAG, "join '%s' try %d: reason %d (%s)", s_info.join_ssid, s_join_fails, e->reason, reason_name(e->reason));
      return;
    }
    if (!s_have_creds) return;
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
    if (!strcmp(s_info.join_state, "joining")) join_ok();
    wifi_ap_record_t ap = {0};
    esp_wifi_sta_get_ap_info(&ap);
    ESP_LOGI(TAG, "got ip: %s (gw " IPSTR ") rssi %d ch %d — http://%s.local/ http://%s/", ip, IP2STR(&e->ip_info.gw),
             ap.rssi, ap.primary, NET_HOSTNAME, ip);
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
    scan_done();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
    ESP_LOGI(TAG, "setup network: a device joined");
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
    ESP_LOGI(TAG, "setup network: a device left");
  } else if (base == IP_EVENT && id == IP_EVENT_GOT_IP6) {
    ip_event_got_ip6_t* e = data;
    ESP_LOGI(TAG, "got ipv6: " IPV6STR, IPV62STR(e->ip6_info.ip));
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

static int radio_on(void);
static void radio_off(void);

void net_get_scan(net_scan_t* out) {
  taskENTER_CRITICAL(&s_mux);
  *out = s_scan;
  taskEXIT_CRITICAL(&s_mux);
}

uint32_t net_setup_ip4(void) {
  if (!s_info.setup || !s_ap) return 0;
  esp_netif_ip_info_t ii;
  return esp_netif_get_ip_info(s_ap, &ii) == ESP_OK ? ii.ip.addr : 0;
}

// One setup password per Tidbyt, made once and kept in NVS: a phone that remembers the network keeps working
// (a new password each time made phones silently fail with the old one). Never logged; shown on screen only.
static void setup_password(char* out, size_t n) {
  nvs_handle_t h;
  size_t len = n;
  if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
    if (nvs_get_str(h, "setup_pw", out, &len) == ESP_OK && strlen(out) == 8) {
      nvs_close(h);
      return;
    }
    for (int i = 0; i < 8; i++) out[i] = (char)('0' + esp_random() % 10);
    out[8] = 0;
    esp_err_t e = nvs_set_str(h, "setup_pw", out);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "made this Tidbyt's setup password (kept; not logged): %s", esp_err_to_name(e));
    return;
  }
  for (int i = 0; i < 8; i++) out[i] = (char)('0' + esp_random() % 10);  // NVS unavailable: per-boot fallback
  out[8] = 0;
}

void net_setup(bool on) {
  if (on == s_info.setup) {
    if (on) esp_wifi_scan_start(NULL, false);  // asked again: refresh the list
    return;
  }
  if (on) {
    if (radio_on()) return;
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    // Digits only: on the 5px LED font W/M/N/H look alike (a user's join failed on exactly that). 8 digits =
    // 10^8, and the network only exists while the setup app is open on a Tidbyt in front of you.
    char ssid[33], pass[12];
    snprintf(ssid, sizeof(ssid), "CLAUDE-TIDBYT-%02X%02X", mac[4], mac[5]);
    setup_password(pass, sizeof(pass));
    wifi_config_t ap = {0};
    strncpy((char*)ap.ap.ssid, ssid, sizeof(ap.ap.ssid) - 1);
    ap.ap.ssid_len = (uint8_t)strlen(ssid);
    strncpy((char*)ap.ap.password, pass, sizeof(ap.ap.password) - 1);
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection = 2;
    ap.ap.channel = 6;  // follows the station's channel once it joins
    esp_err_t e = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (e == ESP_OK) e = esp_wifi_set_config(WIFI_IF_AP, &ap);
    memset(&ap, 0, sizeof(ap));
    if (e != ESP_OK) {
      ESP_LOGE(TAG, "setup network failed: %s", esp_err_to_name(e));
      esp_wifi_set_mode(WIFI_MODE_STA);
      return;
    }
    esp_netif_ip_info_t ii = {0};
    esp_netif_get_ip_info(s_ap, &ii);
    taskENTER_CRITICAL(&s_mux);
    s_info.setup = true;
    snprintf(s_info.setup_ssid, sizeof(s_info.setup_ssid), "%s", ssid);
    snprintf(s_info.setup_pass, sizeof(s_info.setup_pass), "%s", pass);
    snprintf(s_info.setup_ip, sizeof(s_info.setup_ip), IPSTR, IP2STR(&ii.ip));
    s_info.join_state[0] = 0;
    taskEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "setup network ON: '%s' at http://" IPSTR "/ (password on screen, not logged)", ssid, IP2STR(&ii.ip));
    esp_timer_stop(s_close);
    esp_timer_start_once(s_close, 10ULL * 60 * 1000 * 1000);  // controller is paused meanwhile: close by itself
    e = esp_wifi_scan_start(NULL, false);
    if (e != ESP_OK) ESP_LOGW(TAG, "scan start: %s", esp_err_to_name(e));
  } else {
    esp_timer_stop(s_close);
    esp_err_t e = esp_wifi_set_mode(WIFI_MODE_STA);
    taskENTER_CRITICAL(&s_mux);
    s_info.setup = false;
    s_info.setup_ssid[0] = s_info.setup_pass[0] = s_info.setup_ip[0] = 0;
    taskEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "setup network OFF (%s)", esp_err_to_name(e));
    if (!s_have_creds) radio_off();  // nothing to be on: give the RAM back to Bluetooth
  }
}

void net_join(const char* ssid, const char* password) {
  if (!ssid || !ssid[0] || radio_on()) return;
  ESP_LOGI(TAG, "joining '%s' (password %s, not logged)", ssid, password && password[0] ? "given" : "empty");
  esp_timer_stop(s_retry);
  snprintf(s_join_pass, sizeof(s_join_pass), "%s", password ? password : "");
  s_join_fails = 0;
  taskENTER_CRITICAL(&s_mux);
  snprintf(s_info.join_ssid, sizeof(s_info.join_ssid), "%s", ssid);
  snprintf(s_info.join_state, sizeof(s_info.join_state), "joining");
  taskEXIT_CRITICAL(&s_mux);
  set_state(NET_JOINING, "");
  esp_wifi_disconnect();
  sta_config(ssid, s_join_pass);
  esp_err_t e = esp_wifi_connect();
  if (e != ESP_OK) ESP_LOGW(TAG, "esp_wifi_connect: %s", esp_err_to_name(e));
}

// The radio costs ~60KB of internal RAM (shared with Bluetooth + display), so it only runs when there's a
// network to be on, or while the WiFi setup app is open. USB works either way.
static bool s_radio;

static int radio_on(void) {
  if (s_radio) return 0;
  esp_err_t err;
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  if ((err = esp_wifi_init(&init)) != ESP_OK) {
    ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(err));
    return 1;
  }
  esp_wifi_set_storage(WIFI_STORAGE_RAM);  // our own NVS keys, not the driver's
  esp_wifi_set_mode(WIFI_MODE_STA);
  if (s_have_creds) sta_config(s_info.saved_ssid, s_saved_pass);
  if ((err = esp_wifi_start()) != ESP_OK) {
    ESP_LOGE(TAG, "esp_wifi_start: %s", esp_err_to_name(err));
    esp_wifi_deinit();
    return 1;
  }
  // Required for BT + WiFi coexistence on the ESP32 (WIFI_PS_NONE is refused while BT is on).
  err = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
  if (err != ESP_OK) ESP_LOGW(TAG, "set_ps(min modem): %s", esp_err_to_name(err));
  s_radio = true;
  start_mdns();
  ESP_LOGI(TAG, "radio ON (internal RAM free %u)", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  return 0;
}

static void radio_off(void) {
  if (!s_radio) return;
  esp_timer_stop(s_retry);
  mdns_free();
  esp_wifi_stop();
  esp_wifi_deinit();
  s_radio = false;
  taskENTER_CRITICAL(&s_mux);
  s_info.mdns = false;
  s_info.ip[0] = 0;
  taskEXIT_CRITICAL(&s_mux);
  set_state(NET_OFF, "");
  ESP_LOGI(TAG, "radio OFF: no WiFi network saved; USB only (internal RAM free %u)",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

int net_start(const char* baked_ssid, const char* baked_password) {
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
  s_ap = esp_netif_create_default_wifi_ap();
  esp_netif_set_hostname(s_sta, NET_HOSTNAME);
  const esp_timer_create_args_t ta = {.callback = retry_cb, .name = "wifi_retry"};
  CHECK("retry timer", esp_timer_create(&ta, &s_retry));
  const esp_timer_create_args_t tc = {.callback = close_cb, .name = "wifi_setup_close"};
  CHECK("close timer", esp_timer_create(&tc, &s_close));
  CHECK("wifi handler", esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
  CHECK("ip handler", esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
#undef CHECK

  char ssid[33] = "";
  const char* src = "none";
  if (load_creds(ssid, sizeof(ssid), s_saved_pass, sizeof(s_saved_pass))) src = "saved (setup page)";
  else if (baked_ssid && baked_ssid[0]) {
    snprintf(ssid, sizeof(ssid), "%s", baked_ssid);
    snprintf(s_saved_pass, sizeof(s_saved_pass), "%s", baked_password ? baked_password : "");
    src = "baked in (.env)";
  }
  s_have_creds = ssid[0] != 0;
  snprintf(s_info.saved_ssid, sizeof(s_info.saved_ssid), "%s", ssid);
  ESP_LOGI(TAG, "WiFi network: %s%s%s (source: %s)", s_have_creds ? "'" : "", s_have_creds ? ssid : "none",
           s_have_creds ? "'" : "", src);
  if (!s_have_creds) {
    set_state(NET_OFF, "");
    ESP_LOGI(TAG, "radio stays OFF until a network is set up (menu → NETWORK → ✕); USB works");
    return 0;
  }
  return radio_on();
}
