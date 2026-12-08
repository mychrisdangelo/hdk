// HTTP API over WiFi: plain HTTP on :80 and HTTPS on :443 (the Tidbyt's own key, tls_key.c), the same handler on
// both. Every request is handed to the shell (the single owner of app state) exactly like a USB tether request, and
// answered later — immediately for most, minutes later for a parked decision. Requests over :443 carry secure=true
// (pinned pairing; still allowed when HTTPS ONLY is on).
//
//  * The handler reads the body (chunked into PSRAM, capped at HTTP_MAX_BODY → 413), trims long hook strings
//    (core/jsontrim), turns the request into an async copy (httpd_req_async_handler_begin) and returns, so the
//    server keeps serving other sockets while decisions are parked.
//  * Each server is its own httpd task with its own table of parked requests. Everything that touches a socket runs
//    on that server's task: replies from the shell are queued there with httpd_queue_work (the tag's low bit says
//    which server), and hang-ups arrive there via close_fn. One task per table → no races.
//  * Client hang-up (Claude Code answered in the terminal) → httpd closes the session → close_fn finds the
//    parked request on that fd → shell_post_closed → the prompt leaves the screen.
//  * Sockets: lwIP has 16; each server uses 3 itself. The split between :80 and :443 is chosen at boot from HTTPS
//    ONLY (on: 2 + 8, off: 5 + 5).
//  * HTTPS starts a few seconds after boot from its own task: the first boot makes the key then, with the radio on
//    (the hardware RNG is only truly random with WiFi/BT running), and never delays the screen or the controller.
//    It doesn't start at all if internal RAM is too low (logged; plain HTTP keeps working).
#include "http_wifi.h"

#include <esp_event.h>
#include <esp_heap_caps.h>
#include <esp_http_server.h>
#include <esp_attr.h>
#include <esp_https_server.h>
#include <mbedtls/ssl.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <lwip/sockets.h>

#include "core/jsontrim.h"
#include "net.h"
#include "core/router.h"
#include "shell.h"
#include "tls_key.h"

static const char* TAG = "http";

#define MAX_ASYNC 16        // per server: > APP_MAX_PENDING parked + in-flight quick requests
#define RECV_CHUNK 4096
#define HTTPS_START_DELAY_MS 4000    // after boot: WiFi + Bluetooth are up (true RNG), the screen is running
// Checked from the tls task, whose 6 KB stack is still allocated then and comes back when it exits right after.
// HTTPS takes ~9 KB (its 7 KB task stack + state), so free - 9 + 6 >= 16 KB once running. (Was 28 KB, which
// double-counted the tls task: 2478 on WiFi had 23.5 KB at this point and never started HTTPS.)
#define HTTPS_KEEP_INTERNAL (16 * 1024)
#define HTTPS_MIN_INTERNAL (HTTPS_KEEP_INTERNAL + 9 * 1024 - 6 * 1024)
#define HTTPS_STACK 7168            // an ECDHE-ECDSA handshake runs on this task: 3.3 KB peak measured on 2478 (6 handshakes; tls.stack_free_min), was the 10 KB default

typedef struct {
  bool used;
  uint32_t tag;
  int fd;
  httpd_req_t* req;  // async copy
  int64_t t0_us;
  char path[40];     // for logs
} async_t;

typedef struct {
  httpd_handle_t h;
  bool tls;
  async_t a[MAX_ASYNC];  // this server's task only
  uint32_t next_tag;     // this server's task only; low bit = which server (0 plain, 1 TLS)
} server_t;

typedef struct {
  uint32_t tag;
  int status;
  const char* ctype;
  char* body;
  size_t len;
} reply_t;

EXT_RAM_BSS_ATTR static server_t s_srv[2];  // PSRAM: ~2.3 KB of tables, touched by the httpd tasks only
static http_wifi_stats_t s_stats;
static bool s_https_only;
static uint16_t s_sock_http, s_sock_https;

// TLS: key + stats. s_key is touched by the tls task (start / rotate) only; stats by the HTTPS server task.
static tls_key_t s_key;
static struct {
  int64_t hello_us;     // when the current handshake's ClientHello was processed (the HTTPS task runs one at a time)
  size_t hello_int, hello_ps;
  uint32_t handshakes, fail, us_last, us_max, sessions, sessions_max, stack_free_min;
  uint64_t us_sum;
  uint32_t sess_int_max, sess_ps_max;
  bool on, rotating;
  uint32_t serial, gen_ms;
  char pin[45];
} s_tls = {.stack_free_min = UINT32_MAX};

void http_wifi_stats(http_wifi_stats_t* out) { *out = s_stats; }

void http_wifi_tls_info(http_wifi_tls_t* o) {
  memset(o, 0, sizeof(*o));
  o->on = s_tls.on;
  o->rotating = s_tls.rotating;
  o->port = 443;
  memcpy(o->pin, s_tls.pin, sizeof(o->pin));
  o->key_serial = s_tls.serial;
  o->key_gen_ms = s_tls.gen_ms;
  o->handshakes = s_tls.handshakes;
  o->handshake_fail = s_tls.fail;
  o->hs_us_last = s_tls.us_last;
  o->hs_us_max = s_tls.us_max;
  o->hs_us_avg = s_tls.handshakes ? (uint32_t)(s_tls.us_sum / s_tls.handshakes) : 0;
  o->sessions_now = s_tls.sessions;
  o->sessions_max = s_tls.sessions_max;
  o->sess_internal_max = s_tls.sess_int_max;
  o->sess_psram_max = s_tls.sess_ps_max;
  o->stack_free_min = s_tls.stack_free_min == UINT32_MAX ? 0 : s_tls.stack_free_min;
  o->http_sockets = s_sock_http;
  o->https_sockets = s_sock_https;
}

static server_t* srv_of_handle(httpd_handle_t hd) { return hd == s_srv[1].h && hd ? &s_srv[1] : &s_srv[0]; }

static const char* status_line(int status) {
  switch (status) {
    case 200: return "200 OK";
    case 202: return "202 Accepted";            // pairing started
    case 400: return "400 Bad Request";
    case 403: return "403 Forbidden";           // WiFi changes from the LAN; HTTPS ONLY
    case 409: return "409 Conflict";            // pairing busy, prompt already answered
    case 429: return "429 Too Many Requests";   // pairing cooldown after a NO
    case 401: return "401 Unauthorized";
    case 404: return "404 Not Found";
    case 405: return "405 Method Not Allowed";
    case 413: return "413 Payload Too Large";
    case 500: return "500 Internal Server Error";
    case 503: return "503 Service Unavailable";
    default: return status < 300 ? "200 OK" : status < 500 ? "400 Bad Request" : "500 Internal Server Error";
  }
}

static esp_err_t send_json(httpd_req_t* req, int status, const char* json) {
  httpd_resp_set_status(req, status_line(status));
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_sendstr(req, json);
}

static async_t* by_tag(server_t* s, uint32_t tag) {
  for (int i = 0; i < MAX_ASYNC; i++)
    if (s->a[i].used && s->a[i].tag == tag) return &s->a[i];
  return NULL;
}

static int parked_count(void) {  // racy across the two tasks: for stats only
  int n = 0;
  for (int k = 0; k < 2; k++)
    for (int i = 0; i < MAX_ASYNC; i++) n += s_srv[k].a[i].used;
  return n;
}

// ---------------------------------------------------------------- shell → client (runs on the server's task)

static void send_work(void* arg) {
  reply_t* r = arg;
  server_t* s = &s_srv[r->tag & 1];
  async_t* a = by_tag(s, r->tag);
  if (!a) {
    ESP_LOGI(TAG, "tag %u: answer %d dropped — client already gone", (unsigned)r->tag, r->status);
  } else {
    httpd_resp_set_status(a->req, status_line(r->status));
    httpd_resp_set_type(a->req, r->ctype ? r->ctype : "application/json");
    esp_err_t e = httpd_resp_send(a->req, r->body ? r->body : "", (ssize_t)r->len);
    int64_t ms = (esp_timer_get_time() - a->t0_us) / 1000;
    if (e == ESP_OK) {
      s_stats.answered++;
      ESP_LOGI(TAG, "tag %u %s%s → %d (%u bytes) in %lldms", (unsigned)r->tag, s->tls ? "[tls] " : "", a->path, r->status,
               (unsigned)r->len, ms);
    } else {
      s_stats.send_fail++;
      ESP_LOGW(TAG, "tag %u %s → send failed: %s (after %lldms)", (unsigned)r->tag, a->path, esp_err_to_name(e), ms);
    }
    httpd_req_async_handler_complete(a->req);
    a->used = false;
    s_stats.parked_now = (uint32_t)parked_count();
  }
  free(r->body);
  free(r);
}

// Shell task: hand the answer to the task of the server that holds the request. Takes ownership of body.
static void on_reply(uint32_t tag, int status, const char* ctype, char* body, size_t len) {
  server_t* s = &s_srv[tag & 1];
  reply_t* r = malloc(sizeof(*r));
  if (!r || !s->h) {
    ESP_LOGE(TAG, "tag %u: cannot queue answer (%s)", (unsigned)tag, r ? "server down" : "no memory");
    free(r);
    free(body);
    return;
  }
  *r = (reply_t){.tag = tag, .status = status, .ctype = ctype, .body = body, .len = len};
  esp_err_t e = httpd_queue_work(s->h, send_work, r);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "tag %u: httpd_queue_work: %s — answer lost", (unsigned)tag, esp_err_to_name(e));
    s_stats.send_fail++;
    free(r->body);
    free(r);
  }
}

// A session is closing (client hung up, LRU purge, error, or after a normal answer). Runs on that server's task.
static void on_close(httpd_handle_t hd, int fd) {
  server_t* s = srv_of_handle(hd);
  for (int i = 0; i < MAX_ASYNC; i++) {
    async_t* a = &s->a[i];
    if (!a->used || a->fd != fd) continue;
    int64_t sec = (esp_timer_get_time() - a->t0_us) / 1000000;
    ESP_LOGI(TAG, "tag %u %s: client hung up after %llds (answered in the terminal?) → clear on device", (unsigned)a->tag,
             a->path, sec);
    s_stats.hangups++;
    shell_post_closed(TRANSPORT_WIFI, a->tag);
    httpd_req_async_handler_complete(a->req);
    a->used = false;
  }
  s_stats.parked_now = (uint32_t)parked_count();
  close(fd);
}

// ---------------------------------------------------------------- client → shell (server task)

static void header(httpd_req_t* req, const char* name, char* out, size_t n, bool* present) {
  out[0] = 0;
  *present = false;
  size_t len = httpd_req_get_hdr_value_len(req, name);
  if (!len) return;
  *present = true;
  if (len >= n) {  // a token that doesn't fit can't be right; a long host label is just cut
    ESP_LOGW(TAG, "header %s too long (%u bytes)", name, (unsigned)len);
    if (!strcmp(name, "X-Tidbyt-Token")) {
      snprintf(out, n, "-invalid-");
      return;
    }
  }
  httpd_req_get_hdr_value_str(req, name, out, n);
}

// True when the client reached us on the setup network's address (192.168.4.1), not the LAN one.
static bool on_setup_link(int fd) {
  uint32_t ap = net_setup_ip4();
  if (!ap) return false;
  struct sockaddr_storage ss;
  socklen_t sl = sizeof(ss);
  if (getsockname(fd, (struct sockaddr*)&ss, &sl) != 0) return false;
  if (ss.ss_family == AF_INET) return ((struct sockaddr_in*)&ss)->sin_addr.s_addr == ap;
#if LWIP_IPV6
  if (ss.ss_family == AF_INET6) {  // IPv4-mapped (::ffff:a.b.c.d)
    const struct sockaddr_in6* s6 = (const struct sockaddr_in6*)&ss;
    uint32_t v4;
    memcpy(&v4, &s6->sin6_addr.s6_addr[12], 4);
    return v4 == ap;
  }
#endif
  return false;
}

static esp_err_t on_request(httpd_req_t* req) {
  server_t* s = (server_t*)req->user_ctx;
  int64_t t0 = esp_timer_get_time();
  s_stats.requests++;
  if (s->tls) s_stats.requests_tls++;
  const char* method = req->method == HTTP_GET ? "GET" : req->method == HTTP_POST ? "POST" : req->method == HTTP_DELETE ? "DELETE" : NULL;
  size_t path_len = strcspn(req->uri, "?");
  char path[128];
  if (!method || path_len >= sizeof(path)) {
    ESP_LOGW(TAG, "%s %.60s: refused", method ? method : "?", req->uri);
    return send_json(req, method ? 404 : 405, "{\"error\":\"not found\"}");
  }
  memcpy(path, req->uri, path_len);
  path[path_len] = 0;

  char host[24], token[72];
  bool has_host, has_token;
  header(req, "X-Tidbyt-Host", host, sizeof(host), &has_host);
  header(req, "X-Tidbyt-Token", token, sizeof(token), &has_token);
  size_t body_len = req->content_len;
  int fd = httpd_req_to_sockfd(req);
  ESP_LOGI(TAG, "fd %d %s%s %s host=%s token=%s (%u bytes)", fd, s->tls ? "[tls] " : "", method, path,
           has_host ? host : "-", has_token ? "yes" : "no", (unsigned)body_len);

  if (body_len > HTTP_MAX_BODY) {  // drain it (so the client sees our answer, not a reset), then 413
    s_stats.too_large++;
    ESP_LOGW(TAG, "%s %s: body %u > %u bytes → 413", method, path, (unsigned)body_len, (unsigned)HTTP_MAX_BODY);
    // Up to 4x the cap is drained (a few seconds on WiFi); anything bigger, or a stalled sender, is cut off.
    char* sink = body_len <= 4 * HTTP_MAX_BODY ? malloc(RECV_CHUNK) : NULL;
    size_t left = body_len;
    int timeouts = 0;
    while (sink && left) {
      int n = httpd_req_recv(req, sink, left < RECV_CHUNK ? left : RECV_CHUNK);
      if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) continue;
      if (n <= 0) break;
      left -= (size_t)n;
    }
    free(sink);
    send_json(req, 413, "{\"error\":\"payload too large\"}");
    return left ? ESP_FAIL : ESP_OK;
  }

  // One PSRAM block: method\0 path\0 host\0 token\0 body\0 — owned by the shell once posted.
  size_t ml = strlen(method) + 1, pl = path_len + 1, hl = strlen(host) + 1, tl = strlen(token) + 1;
  char* block = heap_caps_malloc(ml + pl + hl + tl + body_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!block) block = malloc(ml + pl + hl + tl + body_len + 1);
  if (!block) {
    ESP_LOGE(TAG, "%s %s: no memory for %u-byte body", method, path, (unsigned)body_len);
    return send_json(req, 503, "{\"error\":\"out of memory\"}");
  }
  char* p = block;
  shell_req_t r = {.block = block, .setup_link = on_setup_link(fd), .secure = s->tls};
  if (r.setup_link) ESP_LOGI(TAG, "fd %d: via the setup network", fd);
  r.method = memcpy(p, method, ml);
  p += ml;
  r.path = memcpy(p, path, pl);
  p += pl;
  memcpy(p, host, hl);
  r.host = has_host ? p : NULL;
  p += hl;
  memcpy(p, token, tl);
  r.token = has_token ? p : NULL;
  p += tl;
  memset(token, 0, sizeof(token));
  char* body = p;
  size_t got = 0;
  int timeouts = 0;
  while (got < body_len) {
    int n = httpd_req_recv(req, body + got, body_len - got < RECV_CHUNK ? body_len - got : RECV_CHUNK);
    if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) continue;
    if (n <= 0) {
      ESP_LOGW(TAG, "%s %s: body read failed after %u/%u bytes (%d)", method, path, (unsigned)got, (unsigned)body_len, n);
      free(block);
      return ESP_FAIL;  // closes the socket
    }
    got += (size_t)n;
  }
  body[got] = 0;
  if (!strncmp(path, "/hooks", 6)) {
    jsontrim_stats_t st;
    size_t n = hook_body_compact(body, got, JSONTRIM_DEFAULT_MAX_FIELD, &st);
    s_stats.trimmed_bytes += (uint32_t)(got - n);
    got = n;
  }
  r.body = body;
  r.body_len = got;

  int slot = -1;
  for (int i = 0; i < MAX_ASYNC && slot < 0; i++)
    if (!s->a[i].used) slot = i;
  httpd_req_t* async = NULL;
  if (slot < 0 || httpd_req_async_handler_begin(req, &async) != ESP_OK) {
    s_stats.rejected++;
    ESP_LOGE(TAG, "%s %s: %s → 503", method, path, slot < 0 ? "too many requests in flight" : "async begin failed");
    free(block);
    return send_json(req, 503, "{\"error\":\"busy\"}");
  }
  uint32_t tag = s->next_tag;
  s->next_tag += 2;  // keeps the low bit: which server
  async_t* a = &s->a[slot];
  *a = (async_t){.used = true, .tag = tag, .fd = fd, .req = async, .t0_us = t0};
  snprintf(a->path, sizeof(a->path), "%.39s", path);
  if (!shell_post_request(TRANSPORT_WIFI, tag, &r)) {
    s_stats.rejected++;
    free(block);
    send_json(async, 503, "{\"error\":\"busy\"}");
    httpd_req_async_handler_complete(async);
    a->used = false;
    return ESP_OK;
  }
  uint32_t now_parked = (uint32_t)parked_count();
  s_stats.parked_now = now_parked;
  if (now_parked > s_stats.parked_max) s_stats.parked_max = now_parked;
  ESP_LOGD(TAG, "tag %u posted (%u in flight)", (unsigned)tag, (unsigned)now_parked);
  return ESP_OK;
}

static httpd_config_t base_config(uint16_t sockets) {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.max_open_sockets = sockets;
  cfg.lru_purge_enable = true;  // httpd never purges a socket with an async (parked) request
  cfg.uri_match_fn = httpd_uri_match_wildcard;
  cfg.close_fn = on_close;
  cfg.stack_size = 6144;
  cfg.core_id = 1;  // core 0 belongs to the radio (WiFi + BT controller + BTstack)
  cfg.recv_wait_timeout = 10;
  cfg.send_wait_timeout = 10;
  cfg.keep_alive_enable = true;  // notice laptops that vanished while a prompt was parked
  cfg.keep_alive_idle = 30;
  cfg.keep_alive_interval = 10;
  cfg.keep_alive_count = 3;
  return cfg;
}

static int register_handlers(server_t* s) {
  const httpd_method_t methods[] = {HTTP_GET, HTTP_POST, HTTP_DELETE};
  for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); i++) {
    httpd_uri_t u = {.uri = "/*", .method = methods[i], .handler = on_request, .user_ctx = s};
    esp_err_t e = httpd_register_uri_handler(s->h, &u);
    if (e != ESP_OK) {
      ESP_LOGE(TAG, "%s: register %d: %s", s->tls ? "https" : "http", methods[i], esp_err_to_name(e));
      return 1;
    }
  }
  return 0;
}

// ---------------------------------------------------------------- HTTPS

// ClientHello processed: a handshake starts (the HTTPS task runs them one at a time). Uses the configured cert.
static int on_cert_select(mbedtls_ssl_context* ssl) {
  (void)ssl;
  s_tls.hello_us = esp_timer_get_time();
  return 0;
}

static void on_tls_session(esp_https_server_user_cb_arg_t* arg) {
  if (arg->user_cb_state == HTTPD_SSL_USER_CB_SESS_CREATE) {
    uint32_t us = s_tls.hello_us ? (uint32_t)(esp_timer_get_time() - s_tls.hello_us) : 0;
    s_tls.hello_us = 0;
    s_tls.handshakes++;
    s_tls.us_last = us;
    s_tls.us_sum += us;
    if (us > s_tls.us_max) s_tls.us_max = us;
    if (++s_tls.sessions > s_tls.sessions_max) s_tls.sessions_max = s_tls.sessions;
    uint32_t sf = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    if (sf < s_tls.stack_free_min) s_tls.stack_free_min = sf;
    s_tls.hello_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_tls.hello_ps = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "[tls] handshake #%u in %u ms (from ClientHello); %u open; task stack free %u B; internal free %u",
             (unsigned)s_tls.handshakes, (unsigned)(us / 1000), (unsigned)s_tls.sessions, (unsigned)sf,
             (unsigned)s_tls.hello_int);
  } else if (arg->user_cb_state == HTTPD_SSL_USER_CB_SESS_CLOSE) {
    if (s_tls.sessions) s_tls.sessions--;
    // What one session held, roughly: free memory right after it goes vs. right after the last handshake (other
    // tasks allocate meanwhile; the max over many closes is the useful number). Freed after this callback, so
    // measured on the next close — good enough for an estimate.
    size_t fi = heap_caps_get_free_size(MALLOC_CAP_INTERNAL), fp = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (s_tls.hello_ps && fp > s_tls.hello_ps && fp - s_tls.hello_ps > s_tls.sess_ps_max) s_tls.sess_ps_max = (uint32_t)(fp - s_tls.hello_ps);
    if (s_tls.hello_int && fi > s_tls.hello_int && fi - s_tls.hello_int > s_tls.sess_int_max) s_tls.sess_int_max = (uint32_t)(fi - s_tls.hello_int);
    ESP_LOGD(TAG, "[tls] session closed (%u open)", (unsigned)s_tls.sessions);
  }
}

static void on_https_event(void* arg, esp_event_base_t base, int32_t id, void* data) {
  (void)arg;
  (void)base;
  if (id == HTTPS_SERVER_EVENT_ERROR) {
    s_tls.fail++;
    s_tls.hello_us = 0;
    const esp_https_server_last_error_t* e = data;
    ESP_LOGW(TAG, "[tls] handshake / session error #%u: %s (tls 0x%x)", (unsigned)s_tls.fail,
             e ? esp_err_to_name(e->last_error) : "?", e ? (unsigned)e->esp_tls_error_code : 0);
  }
}

static int https_start(void) {
  size_t free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  if (free_int < HTTPS_MIN_INTERNAL) {
    ESP_LOGE(TAG, "[tls] NOT starting HTTPS: %u B internal RAM free, need %u (plain HTTP keeps working)",
             (unsigned)free_int, (unsigned)HTTPS_MIN_INTERNAL);
    return 1;
  }
  httpd_ssl_config_t c = HTTPD_SSL_CONFIG_DEFAULT();
  c.httpd = base_config(s_sock_https);
  c.httpd.stack_size = HTTPS_STACK;
  c.httpd.ctrl_port = 32769;  // differs from the plain server's (32768)
  c.port_secure = 443;
  c.servercert = (const uint8_t*)s_key.crt_pem;
  c.servercert_len = s_key.crt_len;
  c.prvtkey_pem = (const uint8_t*)s_key.key_pem;
  c.prvtkey_len = s_key.key_len;
  c.user_cb = on_tls_session;
  c.cert_select_cb = on_cert_select;
  int64_t t0 = esp_timer_get_time();
  esp_err_t e = httpd_ssl_start(&s_srv[1].h, &c);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "[tls] httpd_ssl_start: %s", esp_err_to_name(e));
    s_srv[1].h = NULL;
    return 1;
  }
  if (register_handlers(&s_srv[1])) return 1;
  s_tls.on = true;
  memcpy(s_tls.pin, s_key.pin, sizeof(s_tls.pin));
  s_tls.serial = s_key.serial;
  s_tls.gen_ms = s_key.gen_ms;
  ESP_LOGI(TAG, "[tls] HTTPS API on :443 (key #%u, pin %s; %u sockets; started in %lld ms; internal RAM %u → %u B)",
           (unsigned)s_key.serial, s_key.pin, (unsigned)s_sock_https, (esp_timer_get_time() - t0) / 1000,
           (unsigned)free_int, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  return 0;
}

// A short-lived "tls" task (6 KB internal stack, deleted when done): JOB_START waits until WiFi + BT are up, loads or
// makes the key and starts HTTPS; JOB_ROTATE (FX_TLS → http_wifi_tls_rotate) makes a new key and restarts HTTPS.
// Never two at once (s_tls_busy).
enum { JOB_START, JOB_ROTATE };
static volatile bool s_tls_busy;

static void cert_name(char* cn, size_t n) {
  char unit[8];
  net_unit_id(unit, sizeof(unit));
  snprintf(cn, n, "claude-tidbyt-%s", unit);
  for (char* p = cn; *p; p++)
    if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
}

static void tls_job(void* arg) {
  char cn[32];
  cert_name(cn, sizeof(cn));
  if ((intptr_t)arg == JOB_START) {
    vTaskDelay(pdMS_TO_TICKS(HTTPS_START_DELAY_MS));
    if (tls_key_load_or_make(&s_key, cn)) ESP_LOGE(TAG, "[tls] no HTTPS key: HTTPS off this boot (plain HTTP keeps working)");
    else https_start();
  } else {
    s_tls.rotating = true;
    ESP_LOGW(TAG, "[tls] rotating the HTTPS key (open HTTPS connections close; pinned hooks stop until reconnected)");
    if (!s_key.key_pem) {
      ESP_LOGE(TAG, "[tls] no key loaded: nothing to rotate");
    } else if (tls_key_rotate(&s_key, cn)) {
      ESP_LOGE(TAG, "[tls] rotation failed: keeping the old key");
    } else {
      if (s_srv[1].h) {
        s_tls.on = false;
        httpd_ssl_stop(s_srv[1].h);  // returns once its task has closed every session (close_fn ran for each)
        s_srv[1].h = NULL;
        memset(s_srv[1].a, 0, sizeof(s_srv[1].a));
        s_tls.sessions = 0;
      }
      https_start();
    }
    s_tls.rotating = false;
  }
  ESP_LOGI(TAG, "[tls] job done; tls task stack free %u B", (unsigned)uxTaskGetStackHighWaterMark(NULL));
  s_tls_busy = false;
  vTaskDelete(NULL);
}

static bool tls_job_start(intptr_t job) {
  if (s_tls_busy) {
    ESP_LOGW(TAG, "[tls] busy (making or loading a key): try again in a moment");
    return false;
  }
  s_tls_busy = true;
  // 6 KB internal (NVS writes need an internal stack): ECP keygen + X.509 writing; mbedTLS allocates in PSRAM
  if (xTaskCreatePinnedToCore(tls_job, "tls", 6144, (void*)job, 3, NULL, 1) != pdPASS) {
    s_tls_busy = false;
    ESP_LOGE(TAG, "[tls] cannot start the tls task (internal RAM %u B)", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return false;
  }
  return true;
}

void http_wifi_tls_rotate(void) {
  if (!s_tls.on && !s_key.key_pem) {
    ESP_LOGW(TAG, "[tls] rotation asked but HTTPS isn't set up");
    return;
  }
  bool was = s_tls.rotating;
  s_tls.rotating = true;  // from now (the core shows ROTATING until HTTPS is back with the new key)
  if (!tls_job_start(JOB_ROTATE)) s_tls.rotating = was;
}

// ---------------------------------------------------------------- start

int http_wifi_start(bool https_only) {
  memset(s_srv, 0, sizeof(s_srv));
  s_srv[0] = (server_t){.tls = false, .next_tag = 2};
  s_srv[1] = (server_t){.tls = true, .next_tag = 3};
  s_https_only = https_only;
  // lwIP has 16 sockets, each server keeps 3 for itself: 10 for clients, split by HTTPS ONLY (boot-time).
  s_sock_http = https_only ? 2 : 5;
  s_sock_https = https_only ? 8 : 5;
  httpd_config_t cfg = base_config(s_sock_http);
  cfg.server_port = 80;
  esp_err_t e = httpd_start(&s_srv[0].h, &cfg);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "httpd_start: %s", esp_err_to_name(e));
    return 1;
  }
  if (register_handlers(&s_srv[0])) return 1;
  shell_register_transport(TRANSPORT_WIFI, on_reply);
  ESP_LOGI(TAG, "HTTP API on :80 (max %u sockets, %d in flight, body cap %u; HTTPS ONLY %s → :443 gets %u sockets)",
           (unsigned)s_sock_http, MAX_ASYNC, (unsigned)HTTP_MAX_BODY, https_only ? "on" : "off", (unsigned)s_sock_https);
  esp_event_handler_register(ESP_HTTPS_SERVER_EVENT, HTTPS_SERVER_EVENT_ERROR, on_https_event, NULL);
  if (!tls_job_start(JOB_START)) ESP_LOGE(TAG, "[tls] no HTTPS this boot");
  return 0;
}
