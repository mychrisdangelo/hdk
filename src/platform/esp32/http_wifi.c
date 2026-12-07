// HTTP API over WiFi. Every request is handed to the shell (the single owner of app state) exactly like a USB
// tether request, and answered later — immediately for most, minutes later for a parked decision.
//
//  * The handler reads the body (chunked into PSRAM, capped at HTTP_MAX_BODY → 413), trims long hook strings
//    (core/jsontrim), turns the request into an async copy (httpd_req_async_handler_begin) and returns, so the
//    server keeps serving other sockets while decisions are parked.
//  * Everything that touches a socket runs on the httpd task: replies from the shell are queued there with
//    httpd_queue_work, and hang-ups arrive there via close_fn. One task → no races between "send the answer"
//    and "client went away".
//  * Client hang-up (Claude Code answered in the terminal) → httpd closes the session → close_fn finds the
//    parked request on that fd → shell_post_closed → the prompt leaves the screen.
#include "http_wifi.h"

#include <esp_heap_caps.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <lwip/sockets.h>

#include "core/jsontrim.h"
#include "net.h"
#include "core/router.h"
#include "shell.h"

static const char* TAG = "http";

#define MAX_ASYNC 16        // > APP_MAX_PENDING parked + in-flight quick requests
#define RECV_CHUNK 4096
#define MAX_SOCKETS 13      // CONFIG_LWIP_MAX_SOCKETS (16) - 3 used by httpd itself

typedef struct {
  bool used;
  uint32_t tag;
  int fd;
  httpd_req_t* req;  // async copy
  int64_t t0_us;
  char path[40];     // for logs
} async_t;

typedef struct {
  uint32_t tag;
  int status;
  const char* ctype;
  char* body;
  size_t len;
} reply_t;

static httpd_handle_t s_server;
static async_t s_async[MAX_ASYNC];  // httpd task only
static uint32_t s_next_tag = 1;     // httpd task only
static http_wifi_stats_t s_stats;

void http_wifi_stats(http_wifi_stats_t* out) { *out = s_stats; }

static const char* status_line(int status) {
  switch (status) {
    case 200: return "200 OK";
    case 202: return "202 Accepted";            // pairing started, MCP notifications
    case 400: return "400 Bad Request";
    case 403: return "403 Forbidden";           // WiFi changes from the LAN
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

static async_t* by_tag(uint32_t tag) {
  for (int i = 0; i < MAX_ASYNC; i++)
    if (s_async[i].used && s_async[i].tag == tag) return &s_async[i];
  return NULL;
}

static int parked_count(void) {
  int n = 0;
  for (int i = 0; i < MAX_ASYNC; i++) n += s_async[i].used;
  return n;
}

// ---------------------------------------------------------------- shell → client (runs on the httpd task)

static void send_work(void* arg) {
  reply_t* r = arg;
  async_t* a = by_tag(r->tag);
  if (!a) {
    ESP_LOGI(TAG, "tag %u: answer %d dropped — client already gone", (unsigned)r->tag, r->status);
  } else {
    httpd_resp_set_status(a->req, status_line(r->status));
    httpd_resp_set_type(a->req, r->ctype ? r->ctype : "application/json");
    esp_err_t e = httpd_resp_send(a->req, r->body ? r->body : "", (ssize_t)r->len);
    int64_t ms = (esp_timer_get_time() - a->t0_us) / 1000;
    if (e == ESP_OK) {
      s_stats.answered++;
      ESP_LOGI(TAG, "tag %u %s → %d (%u bytes) in %lldms", (unsigned)r->tag, a->path, r->status, (unsigned)r->len, ms);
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

// Shell task: hand the answer to the httpd task. Takes ownership of body.
static void on_reply(uint32_t tag, int status, const char* ctype, char* body, size_t len) {
  reply_t* r = malloc(sizeof(*r));
  if (!r || !s_server) {
    ESP_LOGE(TAG, "tag %u: cannot queue answer (%s)", (unsigned)tag, r ? "server down" : "no memory");
    free(r);
    free(body);
    return;
  }
  *r = (reply_t){.tag = tag, .status = status, .ctype = ctype, .body = body, .len = len};
  esp_err_t e = httpd_queue_work(s_server, send_work, r);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "tag %u: httpd_queue_work: %s — answer lost", (unsigned)tag, esp_err_to_name(e));
    s_stats.send_fail++;
    free(r->body);
    free(r);
  }
}

// httpd task: a session is closing (client hung up, LRU purge, error, or after a normal answer).
static void on_close(httpd_handle_t hd, int fd) {
  (void)hd;
  for (int i = 0; i < MAX_ASYNC; i++) {
    async_t* a = &s_async[i];
    if (!a->used || a->fd != fd) continue;
    int64_t s = (esp_timer_get_time() - a->t0_us) / 1000000;
    ESP_LOGI(TAG, "tag %u %s: client hung up after %llds (answered in the terminal?) → clear on device", (unsigned)a->tag,
             a->path, s);
    s_stats.hangups++;
    shell_post_closed(TRANSPORT_WIFI, a->tag);
    httpd_req_async_handler_complete(a->req);
    a->used = false;
  }
  s_stats.parked_now = (uint32_t)parked_count();
  close(fd);
}

// ---------------------------------------------------------------- client → shell (httpd task)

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
  int64_t t0 = esp_timer_get_time();
  s_stats.requests++;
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
  ESP_LOGI(TAG, "fd %d %s %s host=%s token=%s (%u bytes)", fd, method, path, has_host ? host : "-",
           has_token ? "yes" : "no", (unsigned)body_len);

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
  shell_req_t r = {.block = block, .setup_link = on_setup_link(fd)};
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
    if (!s_async[i].used) slot = i;
  httpd_req_t* async = NULL;
  if (slot < 0 || httpd_req_async_handler_begin(req, &async) != ESP_OK) {
    s_stats.rejected++;
    ESP_LOGE(TAG, "%s %s: %s → 503", method, path, slot < 0 ? "too many requests in flight" : "async begin failed");
    free(block);
    return send_json(req, 503, "{\"error\":\"busy\"}");
  }
  uint32_t tag = s_next_tag++;
  async_t* a = &s_async[slot];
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

int http_wifi_start(void) {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.server_port = 80;
  cfg.max_open_sockets = MAX_SOCKETS;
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
  esp_err_t e = httpd_start(&s_server, &cfg);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "httpd_start: %s", esp_err_to_name(e));
    return 1;
  }
  const httpd_method_t methods[] = {HTTP_GET, HTTP_POST, HTTP_DELETE};
  for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); i++) {
    httpd_uri_t u = {.uri = "/*", .method = methods[i], .handler = on_request};
    if ((e = httpd_register_uri_handler(s_server, &u)) != ESP_OK) {
      ESP_LOGE(TAG, "register %d: %s", methods[i], esp_err_to_name(e));
      return 1;
    }
  }
  shell_register_transport(TRANSPORT_WIFI, on_reply);
  ESP_LOGI(TAG, "HTTP API on :80 (max %d sockets, %d in flight, body cap %u)", MAX_SOCKETS, MAX_ASYNC,
           (unsigned)HTTP_MAX_BODY);
  return 0;
}
