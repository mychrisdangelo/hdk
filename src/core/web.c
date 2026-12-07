#include "core/web.h"

#include <cJSON.h>

#include "core/jsontrim.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/pairing.h"
#include "core/web_assets.h"

static const char* TAG = "web";

static void reply(fx_list_t* fx, uint32_t id, int status, const char* type, char* body) {
  fx_push_reply(fx, id, status, type, body, body ? strlen(body) : 0);
}

static char* dup(const char* s) {
  size_t n = strlen(s) + 1;
  char* p = malloc(n);  // > 4 KB lands in PSRAM on the device
  if (p) memcpy(p, s, n);
  return p;
}

static void json_reply(fx_list_t* fx, uint32_t id, int status, cJSON* root) {
  char* s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  reply(fx, id, status, "application/json", s);
}

static void error(fx_list_t* fx, uint32_t id, int status, const char* msg) {
  cJSON* r = cJSON_CreateObject();
  cJSON_AddStringToObject(r, "error", msg);
  LOG_W(TAG, "req %u -> %d %s", (unsigned)id, status, msg);
  json_reply(fx, id, status, r);
}

// This Tidbyt's address as other computers should use it: the mDNS name, else the IP.
static void base_url(const app_t* app, char* out, size_t n) {
  snprintf(out, n, "http://%s", app->net_host[0] ? app->net_host : app->net_ip[0] ? app->net_ip : "claude-tidbyt.local");
}

// connect.md with every "TIDBYT" replaced by our URL.
static char* connect_md(const app_t* app) {
  char base[64];
  base_url(app, base, sizeof(base));
  size_t bl = strlen(base), n = 0;
  for (const char* p = WEB_CONNECT_MD; (p = strstr(p, "TIDBYT")); p += 6) n++;
  char* out = malloc(strlen(WEB_CONNECT_MD) + n * bl + 1);
  if (!out) return NULL;
  char* o = out;
  for (const char* p = WEB_CONNECT_MD; *p;) {
    if (!strncmp(p, "TIDBYT", 6)) {
      memcpy(o, base, bl);
      o += bl;
      p += 6;
    } else {
      *o++ = *p++;
    }
  }
  *o = 0;
  return out;
}

static cJSON* home_json(const app_t* app) {
  cJSON* r = cJSON_CreateObject();
  cJSON_AddStringToObject(r, "version", APP_VERSION);
  cJSON* w = cJSON_AddObjectToObject(r, "wifi");
  cJSON_AddStringToObject(w, "state", app->net_state);
  cJSON_AddStringToObject(w, "ip", app->net_ip);
  cJSON_AddStringToObject(w, "ssid", app->wifi_ssid);
  cJSON_AddStringToObject(w, "name", app->net_host);
  cJSON* ss = cJSON_AddArrayToObject(r, "sessions");  // shallow: no commands, prompts or ids (anyone can read it)
  for (int i = 0; i < APP_MAX_SESSIONS; i++) {
    const session_t* s = &app->sessions[i];
    if (!s->used) continue;
    int waiting = 0;
    for (int p = 0; p < APP_MAX_PENDING; p++) waiting += app->pending[p].used && app->pending[p].session == i;
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "project", s->project);
    cJSON_AddStringToObject(o, "host", s->host);
    cJSON_AddStringToObject(o, "status", app_status_name(s->status));
    cJSON_AddStringToObject(o, "focus", s->focus);
    cJSON_AddNumberToObject(o, "waiting", waiting);
    cJSON_AddItemToArray(ss, o);
  }
  cJSON* cs = cJSON_AddArrayToObject(r, "computers");  // names only, in slot order (index = slot rank)
  for (int i = 0; i < APP_MAX_CLIENTS; i++)
    if (app->clients[i].used) cJSON_AddItemToArray(cs, cJSON_CreateString(app->clients[i].name));
  cJSON* c = cJSON_AddObjectToObject(r, "controller");
  cJSON_AddBoolToObject(c, "connected", app->pad.connected);
  cJSON_AddStringToObject(c, "name", app->pad_name);
  return r;
}

static int body_int(const http_req_t* req, const char* key, int* out_bool) {
  cJSON* root = json_parse_bounded(req->body, req->body_len);
  const cJSON* v = cJSON_GetObjectItemCaseSensitive(root, key);
  int n = cJSON_IsNumber(v) ? v->valueint : -1;
  if (out_bool) {
    const cJSON* b = cJSON_GetObjectItemCaseSensitive(root, "allow");
    *out_bool = cJSON_IsBool(b) ? cJSON_IsTrue(b) : -1;
  }
  cJSON_Delete(root);
  return n;
}

bool web_handle(app_t* app, const http_req_t* req, bool authed, uint32_t now, fx_list_t* fx) {
  if (req->setup_link) return false;  // the setup network sees only the setup page
  const bool get = !strcmp(req->method, "GET"), post = !strcmp(req->method, "POST");
  const char* p = req->path;
  if (get && (!strcmp(p, "/") || !strcmp(p, "/claude") || !strcmp(p, "/admin"))) {
    char* html = dup(WEB_INDEX_HTML);
    if (!html) return error(fx, req->req_id, 503, "out of memory"), true;
    reply(fx, req->req_id, 200, "text/html; charset=utf-8", html);
    return true;
  }
  if (get && !strcmp(p, "/connect.md")) {
    LOG_I(TAG, "connect.md fetched (a computer is connecting)");
    char* md = connect_md(app);
    if (!md) return error(fx, req->req_id, 503, "out of memory"), true;
    reply(fx, req->req_id, 200, "text/markdown; charset=utf-8", md);
    return true;
  }
  if (get && !strcmp(p, "/connect.py")) {
    char* py = dup(WEB_CONNECT_PY);
    if (!py) return error(fx, req->req_id, 503, "out of memory"), true;
    reply(fx, req->req_id, 200, "text/x-python; charset=utf-8", py);
    return true;
  }
  if (get && !strcmp(p, "/api/v1/home")) {
    json_reply(fx, req->req_id, 200, home_json(app));
    return true;
  }
  if (!strcmp(p, "/api/v1/answer")) {
    if (!authed) return error(fx, req->req_id, 401, "unauthorized: connect this browser first"), true;
    if (!post) return error(fx, req->req_id, 405, "POST {seq, allow}"), true;
    int allow = -1, seq = body_int(req, "seq", &allow);
    if (seq < 0 || allow < 0) return error(fx, req->req_id, 400, "need {\"seq\": n, \"allow\": true|false}"), true;
    if (!app_answer_permission(app, (uint32_t)seq, allow == 1, now, fx))
      return error(fx, req->req_id, 409, "not waiting any more (answered elsewhere?) or not a yes/no question"), true;
    reply(fx, req->req_id, 200, "application/json", dup("{\"ok\":true}"));
    return true;
  }
  if (!strcmp(p, "/api/v1/computers/forget")) {
    if (!authed) return error(fx, req->req_id, 401, "unauthorized"), true;
    if (!post) return error(fx, req->req_id, 405, "POST {index} or {\"self\": true}"), true;
    int idx = body_int(req, "index", NULL), k = -1, slot = -1;
    if (idx < 0 && req->token && req->body && strstr(req->body, "\"self\"")) {  // uninstall: the caller's own entry
      slot = pair_client_for_token(app, req->token);
      if (slot < 0) return error(fx, req->req_id, 404, "this token isn't a connected computer"), true;
      LOG_I(TAG, "computer '%s' disconnects itself", app->clients[slot].name);
      pair_forget(app, slot, fx);
      reply(fx, req->req_id, 200, "application/json", dup("{\"ok\":true}"));
      return true;
    }
    for (int i = 0; i < APP_MAX_CLIENTS && slot < 0; i++)
      if (app->clients[i].used && ++k == idx) slot = i;
    if (slot < 0) return error(fx, req->req_id, 404, "no such computer"), true;
    LOG_I(TAG, "admin page removes computer '%s'", app->clients[slot].name);
    pair_forget(app, slot, fx);
    reply(fx, req->req_id, 200, "application/json", dup("{\"ok\":true}"));
    return true;
  }
  return false;
}
