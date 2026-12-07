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
static int radio_on(void);
static void radio_off(void);
static void mdns_unique_addrs(void);
static bool s_radio;  // the radio is initialised (see radio_on)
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
static bool s_enabled = true;       // WIFI ON/OFF (NVS "off"); off = radio stays off
static char s_unit[8];              // "2374"
static char s_unique[32];           // "claude-tidbyt-2374"
static bool s_friendly_lost;        // another unit holds claude-tidbyt.local (this radio session)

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
  snprintf(out->unit, sizeof(out->unit), "%s", s_unit);
  snprintf(out->mdns_host, sizeof(out->mdns_host), "%s", s_unique);
  out->friendly = out->mdns && !s_friendly_lost;
  out->friendly_taken = s_friendly_lost;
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

static void nvs_flag(const char* key, uint8_t v) {
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (e == ESP_OK) {
    e = nvs_set_u8(h, key, v);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) ESP_LOGI(TAG, "saved %s=%u", key, v);
  else ESP_LOGE(TAG, "saving %s=%u FAILED: %s", key, v, esp_err_to_name(e));
}

static uint8_t nvs_flag_get(const char* key) {
  nvs_handle_t h;
  uint8_t v = 0;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
    if (nvs_get_u8(h, key, &v) != ESP_OK) v = 0;
    nvs_close(h);
  }
  return v;
}

void net_unit_id(char* out, size_t n) {
  if (!s_unit[0]) {
    uint8_t mac[6] = {0};
    esp_err_t e = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (e != ESP_OK) ESP_LOGE(TAG, "read MAC: %s (unit id 0000)", esp_err_to_name(e));
    snprintf(s_unit, sizeof(s_unit), "%02X%02X", mac[4], mac[5]);
    snprintf(s_unique, sizeof(s_unique), "%s-%02x%02x", NET_HOSTNAME, mac[4], mac[5]);
    ESP_LOGI(TAG, "this unit: TIDBYT %s (mDNS %s.local)", s_unit, s_unique);
  }
  snprintf(out, n, "%s", s_unit);
}

static void join_ok(void) {
  ESP_LOGI(TAG, "join '%s' OK", s_info.join_ssid);
  save_creds(s_info.join_ssid, s_join_pass);
  snprintf(s_saved_pass, sizeof(s_saved_pass), "%s", s_join_pass);
  memset(s_join_pass, 0, sizeof(s_join_pass));
  s_have_creds = true;
  if (!s_enabled || nvs_flag_get("nobaked")) {  // a network that works = WiFi on (and a real network saved)
    ESP_LOGI(TAG, "join OK: WiFi setting ON");
    s_enabled = true;
    nvs_flag("off", 0);
    nvs_flag("nobaked", 0);
  }
  taskENTER_CRITICAL(&s_mux);
  snprintf(s_info.saved_ssid, sizeof(s_info.saved_ssid), "%s", s_info.join_ssid);
  s_info.enabled = true;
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

// The unique name is a delegated mDNS host: it answers with the addresses we give it (v4 + the v6 link-local,
// so a Mac's AAAA query gets an answer too and .local lookups stay fast). Called whenever an address arrives.
static void mdns_unique_addrs(void) {
  if (!s_info.mdns || s_friendly_lost) return;  // lost the friendly name: the unique one is the real hostname
  static mdns_ip_addr_t a4, a6;  // static: this runs on the small sys_evt task; mdns copies the list
  memset(&a4, 0, sizeof(a4));
  memset(&a6, 0, sizeof(a6));
  esp_netif_ip_info_t ii;
  if (esp_netif_get_ip_info(s_sta, &ii) != ESP_OK || !ii.ip.addr) return;
  a4.addr.type = ESP_IPADDR_TYPE_V4;
  a4.addr.u_addr.ip4 = ii.ip;
  esp_ip6_addr_t ll;
  if (esp_netif_get_ip6_linklocal(s_sta, &ll) == ESP_OK) {
    a6.addr.type = ESP_IPADDR_TYPE_V6;
    a6.addr.u_addr.ip6 = ll;
    a4.next = &a6;
  }
  esp_err_t e = mdns_delegate_hostname_set_address(s_unique, &a4);
  if (e == ESP_OK) ESP_LOGI(TAG, "mDNS: %s.local -> " IPSTR "%s", s_unique, IP2STR(&ii.ip), a4.next ? " + ipv6" : "");
  else ESP_LOGW(TAG, "mDNS: %s.local addresses: %s", s_unique, esp_err_to_name(e));
}

static void on_event(void* arg, esp_event_base_t base, int32_t id, void* data) {
  (void)arg;
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    if (s_have_creds && s_enabled) {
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
    if (!s_have_creds || !s_enabled) return;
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
    mdns_unique_addrs();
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
    mdns_unique_addrs();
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
  s_friendly_lost = false;  // try for claude-tidbyt.local again each time the radio comes up
  char unit[8];
  net_unit_id(unit, sizeof(unit));
  e = mdns_hostname_set(NET_HOSTNAME);
  if (e != ESP_OK) ESP_LOGE(TAG, "mdns_hostname_set: %s", esp_err_to_name(e));
  e = mdns_delegate_hostname_add(s_unique, NULL);  // addresses follow in mdns_unique_addrs()
  if (e != ESP_OK) ESP_LOGE(TAG, "mDNS: adding %s.local failed: %s", s_unique, esp_err_to_name(e));
  static char instance[32];
  snprintf(instance, sizeof(instance), "Claude Tidbyt %s", unit);  // unique: no instance-name conflicts either
  mdns_instance_name_set(instance);
  mdns_txt_item_t txt[] = {{"api", "v1"}, {"version", APP_VERSION}, {"hooks", "/hooks"}, {"unit", unit}};
  e = mdns_service_add(instance, NET_SERVICE, "_tcp", 80, txt, sizeof(txt) / sizeof(txt[0]));
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "mdns_service_add: %s", esp_err_to_name(e));
    return;
  }
  taskENTER_CRITICAL(&s_mux);
  s_info.mdns = true;
  taskEXIT_CRITICAL(&s_mux);
  ESP_LOGI(TAG, "mDNS: %s.local (own name) + %s.local (friendly, if no other Tidbyt has it) + %s._tcp port 80",
           s_unique, NET_HOSTNAME, NET_SERVICE);
  mdns_unique_addrs();
}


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
    if (!s_have_creds || !s_enabled) radio_off();  // nothing to be on: give the RAM back to Bluetooth
  }
}

void net_scan(bool on) {
  if (on) {
    if (radio_on()) {
      ESP_LOGE(TAG, "scan: radio would not start");
      return;
    }
    esp_err_t e = esp_wifi_scan_start(NULL, false);
    if (e == ESP_OK) ESP_LOGI(TAG, "scan started (choose WiFi on the Tidbyt)");
    else ESP_LOGW(TAG, "scan start: %s (busy joining? the list refreshes on the next try)", esp_err_to_name(e));
  } else {
    bool joining = s_info.join_state[0] && !strcmp(s_info.join_state, "joining");
    if (!s_info.setup && !joining && (!s_have_creds || !s_enabled)) {
      ESP_LOGI(TAG, "choose WiFi closed: nothing to be on, radio off");
      radio_off();
    } else {
      ESP_LOGI(TAG, "choose WiFi closed (radio stays: %s)", s_info.setup ? "setup network" : joining ? "joining" : "saved network");
    }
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
  if (s_have_creds && s_enabled) sta_config(s_info.saved_ssid, s_saved_pass);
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
  ESP_LOGI(TAG, "radio OFF (%s): USB only (internal RAM free %u)",
           !s_enabled ? "WiFi switched off" : "no WiFi network saved",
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
  char unit[8];
  net_unit_id(unit, sizeof(unit));
  esp_netif_set_hostname(s_sta, s_unique);  // DHCP: the router lists each unit under its own name
  const esp_timer_create_args_t ta = {.callback = retry_cb, .name = "wifi_retry"};
  CHECK("retry timer", esp_timer_create(&ta, &s_retry));
  const esp_timer_create_args_t tc = {.callback = close_cb, .name = "wifi_setup_close"};
  CHECK("close timer", esp_timer_create(&tc, &s_close));
  CHECK("wifi handler", esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
  CHECK("ip handler", esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
#undef CHECK

  char ssid[33] = "";
  const char* src = "none";
  s_enabled = !nvs_flag_get("off");
  bool nobaked = nvs_flag_get("nobaked");
  if (load_creds(ssid, sizeof(ssid), s_saved_pass, sizeof(s_saved_pass))) src = "saved (setup page)";
  else if (nobaked && baked_ssid && baked_ssid[0]) src = "none (FORGET WIFI: the .env network is ignored)";
  else if (baked_ssid && baked_ssid[0]) {
    snprintf(ssid, sizeof(ssid), "%s", baked_ssid);
    snprintf(s_saved_pass, sizeof(s_saved_pass), "%s", baked_password ? baked_password : "");
    src = "baked in (.env)";
  }
  s_have_creds = ssid[0] != 0;
  snprintf(s_info.saved_ssid, sizeof(s_info.saved_ssid), "%s", ssid);
  ESP_LOGI(TAG, "WiFi network: %s%s%s (source: %s)", s_have_creds ? "'" : "", s_have_creds ? ssid : "none",
           s_have_creds ? "'" : "", src);
  taskENTER_CRITICAL(&s_mux);
  s_info.enabled = s_enabled;
  taskEXIT_CRITICAL(&s_mux);
  if (!s_enabled) {
    set_state(NET_OFF, "");
    ESP_LOGI(TAG, "WiFi is switched OFF on the Tidbyt (PS → NETWORK → WIFI ON): radio stays off, USB only");
    return 0;
  }
  if (!s_have_creds) {
    set_state(NET_OFF, "");
    ESP_LOGI(TAG, "radio stays OFF until a network is set up (PS → NETWORK → SET UP WIFI, or tb.py wifi); USB works");
    return 0;
  }
  return radio_on();
}

void net_enable(bool on) {
  ESP_LOGI(TAG, "WIFI %s (from the Tidbyt's NETWORK menu)", on ? "ON" : "OFF");
  s_enabled = on;
  nvs_flag("off", on ? 0 : 1);
  taskENTER_CRITICAL(&s_mux);
  s_info.enabled = on;
  taskEXIT_CRITICAL(&s_mux);
  if (!on) {
    if (s_info.setup) net_setup(false);  // radio_off follows from it
    radio_off();
    return;
  }
  if (!s_have_creds) {
    ESP_LOGI(TAG, "WiFi on, but no network saved: set one up (NETWORK → SET UP WIFI, or tb.py wifi)");
    return;
  }
  if (s_radio) {  // the setup network kept the radio on: join the saved network now
    sta_config(s_info.saved_ssid, s_saved_pass);
    set_state(NET_JOINING, "");
    esp_err_t e = esp_wifi_connect();
    if (e != ESP_OK) ESP_LOGW(TAG, "esp_wifi_connect: %s", esp_err_to_name(e));
    return;
  }
  if (radio_on()) ESP_LOGE(TAG, "WIFI ON: radio failed to start");
}

void net_wipe_saved(void) {
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (e == ESP_OK) {
    nvs_erase_key(h, "ssid");
    nvs_erase_key(h, "pass");
    e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) ESP_LOGI(TAG, "reset: saved network erased");
  else ESP_LOGE(TAG, "reset: erasing the saved network FAILED: %s", esp_err_to_name(e));
  nvs_flag("nobaked", 1);  // the .env network baked into the build doesn't come back either
  nvs_flag("off", 0);      // WiFi ON (the default), so the setup network can start
}

void net_forget(void) {
  ESP_LOGI(TAG, "FORGET WIFI '%s' (from the Tidbyt's NETWORK menu; password never logged)", s_info.saved_ssid);
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (e == ESP_OK) {
    nvs_erase_key(h, "ssid");
    nvs_erase_key(h, "pass");
    e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) ESP_LOGI(TAG, "saved network erased from NVS");
  else ESP_LOGE(TAG, "erasing the saved network FAILED: %s", esp_err_to_name(e));
  nvs_flag("nobaked", 1);  // don't fall back to the .env network at the next boot
  s_have_creds = false;
  memset(s_saved_pass, 0, sizeof(s_saved_pass));
  esp_timer_stop(s_retry);
  taskENTER_CRITICAL(&s_mux);
  s_info.saved_ssid[0] = 0;
  taskEXIT_CRITICAL(&s_mux);
  if (s_radio && !s_info.setup) {
    esp_wifi_disconnect();
    radio_off();
  } else if (s_radio) {
    esp_wifi_disconnect();
    sta_config("", "");
    set_state(NET_OFF, "");
  }
}

void net_poll(void) {
  if (!s_info.mdns || s_friendly_lost) return;
  static char host[65];  // static: shell task stack is tight
  if (mdns_hostname_get(host) != ESP_OK) return;
  if (!strcmp(host, NET_HOSTNAME)) return;
  // The responder lost the probe for claude-tidbyt.local and renamed itself (claude-tidbyt-2, …): another Tidbyt
  // has the friendly name. Answer only our own unique name, as the real hostname (no confusing "-2" name).
  ESP_LOGW(TAG, "mDNS: another Tidbyt answers %s.local (we were renamed '%s'): this unit is %s.local only",
           NET_HOSTNAME, host, s_unique);
  s_friendly_lost = true;
  mdns_delegate_hostname_remove(s_unique);
  esp_err_t e = mdns_hostname_set(s_unique);
  if (e != ESP_OK) ESP_LOGE(TAG, "mdns_hostname_set(%s): %s", s_unique, esp_err_to_name(e));
}
