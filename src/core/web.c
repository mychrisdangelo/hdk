#include "core/web.h"

#include <cJSON.h>

#include "core/jsontrim.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/api_json.h"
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

// This Tidbyt's address as other computers should use it: its own mDNS name (claude-tidbyt-2374.local: unique, so
// hooks never land on the other Tidbyt when two share a network), else the IP.
// Where other computers reach this Tidbyt: https:// once it has its key (the hooks pin it), else http://.
static void base_url(const app_t* app, char* out, size_t n) {
  const char* h = app->net_host[0] ? app->net_host : app->net_ip[0] ? app->net_ip : "claude-tidbyt.local";
  if (app->tls.on && app->tls.port && app->tls.port != 443) snprintf(out, n, "https://%s:%u", h, (unsigned)app->tls.port);
  else snprintf(out, n, "%s://%s", app->tls.on ? "https" : "http", h);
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

// GET /api/v1/home: what the page shows anyone who can reach it. "via" = the link THIS request came over ("usb":
// the USB bridge on the Mac; "network": WiFi or the simulator's HTTP), so the page can say which it is on.
static cJSON* home_json(const app_t* app, const http_req_t* req, bool authed, uint32_t now) {
  cJSON* r = cJSON_CreateObject();
  cJSON_AddStringToObject(r, "version", APP_VERSION);
  cJSON_AddStringToObject(r, "commit", app_build_commit());
  cJSON_AddStringToObject(r, "built", app_build_date());
  cJSON* u = cJSON_AddObjectToObject(r, "unit");
  cJSON_AddStringToObject(u, "id", app->unit_id);
  cJSON_AddStringToObject(u, "name", app->unit_name);
  cJSON_AddStringToObject(u, "tidbyt_name", app->tidbyt_name);  // "" = none (POST /api/v1/tidbyt_name)
  cJSON_AddStringToObject(u, "host", app->net_host);    // its own .local name (unique)
  cJSON_AddStringToObject(u, "alias", app->net_alias);  // "claude-tidbyt.local" while it holds it
  cJSON_AddBoolToObject(u, "alias_taken", app->net_alias_taken);
  net_mode_t m = app_net_mode(app);
  char title[24], detail[128];
  app_net_mode_text(app, " \xc2\xb7 ", title, sizeof(title), detail, sizeof(detail));  // " · "
  cJSON* mo = cJSON_AddObjectToObject(r, "mode");
  cJSON_AddStringToObject(mo, "id", app_net_mode_id(m));
  cJSON_AddStringToObject(mo, "title", title);
  cJSON_AddStringToObject(mo, "detail", detail);
  cJSON_AddStringToObject(r, "via", req->trusted ? "usb" : "network");
  cJSON_AddBoolToObject(r, "secure", req->secure);  // this page came over HTTPS
  cJSON* tl = cJSON_AddObjectToObject(r, "tls");     // public facts (the pin is in every TLS handshake anyway)
  cJSON_AddBoolToObject(tl, "on", app->tls.on);
  cJSON_AddNumberToObject(tl, "port", app->tls.port);
  cJSON_AddStringToObject(tl, "pin", app->tls.pin);
  cJSON_AddBoolToObject(tl, "https_only", app->tls.https_only);
  cJSON_AddBoolToObject(tl, "rotating", app->tls.rotating);
  char url[64] = "";  // where OTHER computers reach it ("" = they can't: USB only / setting up / connecting)
  if (m == NET_MODE_WIFI && app->net_ip[0]) base_url(app, url, sizeof(url));
  cJSON_AddStringToObject(r, "url", url);
  cJSON* w = cJSON_AddObjectToObject(r, "wifi");
  cJSON_AddStringToObject(w, "state", app->net_state);
  cJSON_AddBoolToObject(w, "on", app->wifi_enabled);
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
    cJSON_AddStringToObject(o, "name", s->focus);
    cJSON_AddStringToObject(o, "nickname", s->focus);  // older name of "name"
    cJSON_AddStringToObject(o, "focus", s->focus);  // old name of "nickname"
    cJSON_AddStringToObject(o, "branch", s->branch);
    cJSON_AddNumberToObject(o, "waiting", waiting);
    cJSON_AddItemToArray(ss, o);
  }
  cJSON* cs = cJSON_AddArrayToObject(r, "computers");  // names only, in slot order (index = slot rank)
  for (int i = 0; i < APP_MAX_CLIENTS; i++)
    if (app->clients[i].used) cJSON_AddItemToArray(cs, cJSON_CreateString(app->clients[i].name));
  cJSON* seen = cJSON_AddArrayToObject(r, "computers_seen_s");  // same order: seconds since its last request, -1 never
  for (int i = 0; i < APP_MAX_CLIENTS; i++)
    if (app->clients[i].used)
      cJSON_AddItemToArray(seen, cJSON_CreateNumber(app->client_seen[i] ? (double)((now - app->client_seen[i]) / 1000) : -1));
  {  // same order again, one object each: what it uses its key for (since restart), its hooks' host, and "self" =
     // the key on this request. uses/host only for a connected browser or the USB cable.
    int me = req->token ? pair_client_for_token(app, req->token) : -1;
    cJSON* ci = cJSON_AddArrayToObject(r, "computers_info");
    for (int i = 0; i < APP_MAX_CLIENTS; i++) {
      if (!app->clients[i].used) continue;
      cJSON* o = cJSON_CreateObject();
      cJSON_AddStringToObject(o, "name", app->clients[i].name);
      cJSON_AddNumberToObject(o, "seen_s", app->client_seen[i] ? (double)((now - app->client_seen[i]) / 1000) : -1);
      cJSON_AddBoolToObject(o, "self", i == me);
      if (authed) {
        cJSON* u = cJSON_AddArrayToObject(o, "uses");
        if (app->client_used[i] & CLIENT_USED_HOOKS) cJSON_AddItemToArray(u, cJSON_CreateString("hooks"));
        if (app->client_used[i] & CLIENT_USED_PAGE) cJSON_AddItemToArray(u, cJSON_CreateString("page"));
        cJSON_AddStringToObject(o, "host", app->client_host[i]);
        cJSON_AddStringToObject(o, "link", api_client_link(app, i));  // https / http / both / "" since restart
      }
      cJSON_AddItemToArray(ci, o);
    }
  }
  cJSON* c = cJSON_AddObjectToObject(r, "controller");
  cJSON_AddBoolToObject(c, "connected", app->pad.connected);
  cJSON_AddStringToObject(c, "name", app->pad_name);
  cJSON_AddStringToObject(c, "yes", app_button_label(app, BTN_CROSS));  // the controller in use (PS when none yet)
  cJSON_AddStringToObject(c, "no", app_button_label(app, BTN_CIRCLE));
  {  // the page's Remote: each button's name on the controller in use, and which role sits where on the face
    face_layout_t rl = app_face_layout(app, app_pad_kind(app));
    cJSON* rm = cJSON_AddObjectToObject(c, "remote");
    static const struct {
      const char* id;
      button_t role;
    } R[] = {{"cross", BTN_CROSS}, {"circle", BTN_CIRCLE}, {"square", BTN_SQUARE}, {"triangle", BTN_TRIANGLE},
             {"ps", BTN_PS},       {"options", BTN_OPTIONS}, {"create", BTN_CREATE}, {"l1", BTN_L1},
             {"r1", BTN_R1},       {"l2", BTN_L2},           {"r2", BTN_R2}};
    cJSON* names = cJSON_AddObjectToObject(rm, "names");  // role → printed name ("✕" / "A", "PS" / "HOME")
    for (size_t i = 0; i < sizeof(R) / sizeof(R[0]); i++)
      cJSON_AddStringToObject(names, R[i].id, app_button_label(app, R[i].role));
    static const struct {
      const char* pos;
      button_t at;
    } P[] = {{"bottom", BTN_CROSS}, {"right", BTN_CIRCLE}, {"left", BTN_SQUARE}, {"top", BTN_TRIANGLE}};
    cJSON* face = cJSON_AddObjectToObject(rm, "face");  // position → role (Nintendo / Japan: YES on the right)
    for (size_t i = 0; i < 4; i++)
      for (size_t j = 0; j < 4; j++)
        if (padmap_role_position(rl, R[j].role) == P[i].at) cJSON_AddStringToObject(face, P[i].pos, R[j].id);
  }
  // the page's Controller section: what's connected, and the pairing search (started here or on the Tidbyt)
  pad_kind_t k = app_pad_kind(app);
  cJSON_AddStringToObject(c, "kind", padmap_kind_id(k));  // connected, else the last one used
  cJSON_AddStringToObject(c, "kind_name", padmap_kind_name(k));
  if (app->pad.connected) {
    if (app->pad.battery != PAD_BATTERY_UNKNOWN) cJSON_AddNumberToObject(c, "battery_pct", app->pad.battery * 100 / 254);
    cJSON_AddNumberToObject(c, "hz", app->pad_hz);
    cJSON_AddNumberToObject(c, "gap_ms", app->pad_gap_ms);
  }
  cJSON* pr = cJSON_AddObjectToObject(c, "pairing");
  cJSON_AddStringToObject(pr, "state", app_pair_state_id(app));  // searching | connected | timed_out | stopped | closed | idle
  const bool searching = app->view == VIEW_PAIR;
  cJSON_AddBoolToObject(pr, "from_page", searching && app->pair_web_until);
  if (searching && app->pair_web_until && (int32_t)(app->pair_web_until - now) > 0)
    cJSON_AddNumberToObject(pr, "left_s", (app->pair_web_until - now + 999) / 1000);
  if (searching) cJSON_AddStringToObject(pr, "found", app->pad_found);  // a controller seen, not yet connected
  if (app->pair_result == PAIR_RES_CONNECTED) cJSON_AddStringToObject(pr, "connected_name", app->pair_result_name);
  if (app->pair_result != PAIR_RES_NONE)
    cJSON_AddNumberToObject(pr, "result_s_ago", (double)((now - app->pair_result_at) / 1000));
  cJSON* how = cJSON_AddArrayToObject(pr, "how_to");  // the pairing screen's own instructions, last kind first
  for (int i = 0; i < app_pair_how_to_count(); i++) {
    pad_kind_t hk;
    const char* t = app_pair_how_to(i, &hk);
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "kind", padmap_kind_id(hk));
    cJSON_AddStringToObject(o, "text", t);
    if (hk == k) cJSON_InsertItemInArray(how, 0, o);
    else cJSON_AddItemToArray(how, o);
  }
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
    json_reply(fx, req->req_id, 200, home_json(app, req, authed, now));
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
  // POST /api/v1/controller/pair {"forget": bool} | POST /api/v1/controller/stop — the page's Controller section.
  // Authed like every page action (token, or the USB cable); the setup network never gets here (top of web_handle).
  if (!strcmp(p, "/api/v1/controller/pair") || !strcmp(p, "/api/v1/controller/stop")) {
    if (!authed) return error(fx, req->req_id, 401, "unauthorized: connect this browser first"), true;
    if (!post) return error(fx, req->req_id, 405, "POST"), true;
    const char* why = "";
    int st;
    if (!strcmp(p, "/api/v1/controller/stop")) {
      st = app_controller_pair_stop(app, now, fx, &why);
    } else {
      cJSON* root = json_parse_bounded(req->body, req->body_len);
      const bool forget = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "forget"));
      cJSON_Delete(root);
      LOG_I(TAG, "page: pair a controller%s (from %s)", forget ? " after forgetting all" : "",
            req->trusted ? "the USB cable" : "the network");
      st = app_controller_pair(app, forget, now, fx, &why);
    }
    if (st != 200) return error(fx, req->req_id, st, why), true;
    cJSON* r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddStringToObject(r, "state", app_pair_state_id(app));
    json_reply(fx, req->req_id, 200, r);
    return true;
  }
  // POST /api/v1/computers/name {"index": n | "self": true, "name": "Desk Mac"}: rename a computer (the page renames any,
  // a computer itself with "self"). 1..23 printable characters, trimmed. Saved on the Tidbyt. Never logs keys.
  if (!strcmp(p, "/api/v1/computers/name")) {
    if (!authed) return error(fx, req->req_id, 401, "unauthorized: connect this browser first"), true;
    if (!post) return error(fx, req->req_id, 405, "POST {\"index\": n or \"self\": true, \"name\": \"...\"}"), true;
    cJSON* root = json_parse_bounded(req->body, req->body_len);
    const cJSON* jn = cJSON_GetObjectItemCaseSensitive(root, "name");
    const cJSON* ji = cJSON_GetObjectItemCaseSensitive(root, "index");
    const bool self = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "self"));
    const bool has_name = cJSON_IsString(jn);
    char name[64] = "";
    if (has_name) snprintf(name, sizeof(name), "%s", jn->valuestring);
    int idx = cJSON_IsNumber(ji) ? ji->valueint : -1;
    cJSON_Delete(root);
    int slot = -1;
    if (self) {
      slot = req->token ? pair_client_for_token(app, req->token) : -1;
      if (slot < 0) return error(fx, req->req_id, 404, "this key isn't a connected computer"), true;
    } else {
      for (int i = 0, k = -1; i < APP_MAX_CLIENTS && slot < 0; i++)
        if (app->clients[i].used && ++k == idx) slot = i;
      if (slot < 0) return error(fx, req->req_id, 404, "no such computer"), true;
    }
    char clean[APP_CLIENT_NAME_MAX + 1];
    if (!has_name || !pair_name_ok(name, clean, sizeof(clean))) {
      LOG_W(TAG, "req %u: computer name refused", (unsigned)req->req_id);
      return error(fx, req->req_id, 400, "need a name of 1-23 printable characters"), true;
    }
    LOG_I(TAG, "%s renames computer '%s' (from %s)", self ? "the computer itself" : "the page", app->clients[slot].name,
          req->trusted ? "the USB cable" : "the network");
    pair_rename(app, slot, clean, fx);
    cJSON* r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddStringToObject(r, "name", app->clients[slot].name);
    json_reply(fx, req->req_id, 200, r);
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
