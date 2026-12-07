#include "core/router.h"
#include "core/app_internal.h"
#include "core/mcp.h"
#include "core/pairing.h"
#include "core/web.h"
#include "core/setup_page.h"

#include <cJSON.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "core/ui/fb.h"

static const char* TAG = "router";

static const struct {
  const char* name;
  uint32_t bit;
} BUTTONS[] = {
    {"up", BTN_UP},       {"down", BTN_DOWN},       {"left", BTN_LEFT},     {"right", BTN_RIGHT},
    {"cross", BTN_CROSS}, {"circle", BTN_CIRCLE},   {"square", BTN_SQUARE}, {"triangle", BTN_TRIANGLE},
    {"l1", BTN_L1},       {"r1", BTN_R1},           {"l2", BTN_L2},         {"r2", BTN_R2},
    {"l3", BTN_L3},       {"r3", BTN_R3},           {"create", BTN_CREATE}, {"options", BTN_OPTIONS},
    {"ps", BTN_PS},       {"mute", BTN_MUTE},
};

uint32_t router_button_from_name(const char* name) {
  if (!name) return 0;
  for (size_t i = 0; i < sizeof(BUTTONS) / sizeof(BUTTONS[0]); i++)
    if (!strcmp(BUTTONS[i].name, name)) return BUTTONS[i].bit;
  return 0;
}

static char* dup_str(const char* s) {
  size_t n = strlen(s) + 1;
  char* p = malloc(n);
  if (p) memcpy(p, s, n);
  return p;
}

static void reply_json(fx_list_t* fx, uint32_t id, int status, char* body) {
  fx_push_reply(fx, id, status, "application/json", body, body ? strlen(body) : 0);
}

static void reply_error(fx_list_t* fx, uint32_t id, int status, const char* msg) {
  char buf[200], esc[160];
  size_t k = 0;  // JSON-escape: messages may quote things (the MCP 401 quotes the --header to add)
  for (const char* s = msg; *s && k + 2 < sizeof(esc); s++) {
    if (*s == '"' || *s == '\\') esc[k++] = '\\';
    esc[k++] = *s;
  }
  esc[k] = 0;
  snprintf(buf, sizeof(buf), "{\"error\":\"%s\"}", esc);
  LOG_W(TAG, "req %u -> %d %s", (unsigned)id, status, msg);
  reply_json(fx, id, status, dup_str(buf));
}

static char* health_json(const app_t* app, uint32_t now, bool authed) {
  CORE_PSRAM_BSS static char buf[1536];  // static: the core runs on one task, whose stack is small (device: shell, 8-10 KB)
  if (!authed) {  // anyone on the LAN may ask "are you there?" — nothing more
    snprintf(buf, sizeof(buf), "{\"ok\":true,\"name\":\"claude-tidbyt\",\"api\":1,\"version\":\"%s\",\"auth\":true,"
             "\"authed\":false,\"pair\":1}", APP_VERSION);
    return dup_str(buf);
  }
  char net[96] = "";
  if (app->net_state[0])
    snprintf(net, sizeof(net), ",\"wifi\":\"%s\",\"ip\":\"%s\",\"mdns\":\"%s\"", app->net_state, app->net_ip, app->net_host);
  snprintf(buf, sizeof(buf),
           "{\"ok\":true,\"name\":\"claude-tidbyt\",\"api\":1,\"version\":\"%s\",\"transport\":\"%s\",\"uptime_ms\":%u,"
           "\"sessions\":%d,\"pending\":%d,\"auth\":%s,\"authed\":true,\"pair\":1%s%s%s}",
           APP_VERSION, app->transport, (unsigned)(now - app->boot_ms), app_session_count(app), app_pending_count(app),
           app->token[0] ? "true" : "false", net, app->health_extra[0] ? ",\"device\":" : "", app->health_extra);
  return dup_str(buf);
}

// Constant-time compare (no early exit on the first wrong byte).
static bool token_eq(const char* a, const char* b) {
  size_t na = strlen(a), nb = strlen(b);
  unsigned char d = (unsigned char)(na != nb);
  for (size_t i = 0; i < nb; i++) d |= (unsigned char)(a[i < na ? i : 0] ^ b[i]);
  return d == 0;
}

static bool is_authed(const app_t* app, const http_req_t* req) {
  if (req->trusted || !app->token[0]) return true;  // USB tether, or a dev sim without a token
  if (!req->token) return false;
  if (pair_client_for_token(app, req->token) >= 0) return true;  // a computer approved on the controller
  return token_eq(req->token, app->token);  // the developer token baked in at flash time
}

static char* state_json(const app_t* app) {
  cJSON* root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "view", app_view_name(app->view));
  if (app->view == VIEW_MENU) {  // which row is selected (tests / tools drive the menu by name)
    menu_item_t items[APP_MENU_MAX];
    int n = app_menu_items(app, items, APP_MENU_MAX);
    if (n > 0) cJSON_AddStringToObject(root, "menu_row", menu_row_id(&items[app_menu_resolve(app, items, n)]));
    char path[APP_MENU_DEPTH + 1][32];  // where in the menu stack: ["home", "session:hdk", "mode"]
    int d = app_menu_path(app, path, APP_MENU_DEPTH + 1);
    cJSON* mp = cJSON_AddArrayToObject(root, "menu_path");
    for (int i = 0; i < d; i++) cJSON_AddItemToArray(mp, cJSON_CreateString(path[i]));
  }
  {  // the controller the screen labels follow, and what its face buttons do (CONTROLLER SETTINGS)
    pad_kind_t k = app_pad_kind(app);
    face_layout_t l = app_face_layout(app, k);
    cJSON* c = cJSON_AddObjectToObject(root, "controller");
    cJSON_AddStringToObject(c, "kind", padmap_kind_id(k));
    cJSON_AddBoolToObject(c, "connected", app->pad.connected);
    cJSON_AddStringToObject(c, "name", app->pad_name);
    cJSON_AddStringToObject(c, "layout", padmap_layout_name(k, l));
    cJSON_AddStringToObject(c, "confirm", padmap_button_name(k, l, BTN_CROSS));
    cJSON_AddStringToObject(c, "back", padmap_button_name(k, l, BTN_CIRCLE));
    cJSON_AddStringToObject(c, "menu", padmap_button_name(k, l, BTN_PS));
  }
  cJSON* ss = cJSON_AddArrayToObject(root, "sessions");
  for (int i = 0; i < APP_MAX_SESSIONS; i++) {
    const session_t* s = &app->sessions[i];
    if (!s->used) continue;
    cJSON* o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "slot", i);
    cJSON_AddStringToObject(o, "host", s->host);
    cJSON_AddStringToObject(o, "session_id", s->id);
    cJSON_AddStringToObject(o, "project", s->project);
    cJSON_AddStringToObject(o, "status", app_status_name(s->status));
    cJSON_AddStringToObject(o, "tool", s->tool);
    cJSON_AddStringToObject(o, "detail", s->detail);
    cJSON_AddNumberToObject(o, "subagents", s->subagents);
    cJSON_AddStringToObject(o, "mode", s->mode);
    cJSON_AddStringToObject(o, "focus", s->focus);
    cJSON_AddStringToObject(o, "mode_next", s->mode_next);
    cJSON_AddNumberToObject(o, "bg_tasks", s->bg_tasks);
    cJSON_AddBoolToObject(o, "focused", i == app->focus_session);
    cJSON_AddItemToArray(ss, o);
  }
  cJSON* ps = cJSON_AddArrayToObject(root, "pending");
  for (int i = 0; i < APP_MAX_PENDING; i++) {
    const pending_t* p = &app->pending[i];
    if (!p->used) continue;
    cJSON* o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "seq", p->seq);
    cJSON_AddNumberToObject(o, "req_id", p->req_id);
    cJSON_AddStringToObject(o, "kind", p->kind == PEND_PERMISSION ? "permission" : p->kind == PEND_STOP ? "stop" : "question");
    cJSON_AddStringToObject(o, "host", app->sessions[p->session].host);
    cJSON_AddStringToObject(o, "session_id", app->sessions[p->session].id);
    cJSON_AddStringToObject(o, "tool", p->tool);
    cJSON_AddStringToObject(o, "detail", p->detail);
    cJSON_AddNumberToObject(o, "question", p->q_index);
    cJSON_AddNumberToObject(o, "cursor", p->cursor);
    cJSON_AddBoolToObject(o, "focused", app->view == VIEW_PROMPT && i == app->focus_pending);
    cJSON_AddItemToArray(ps, o);
  }
  char* s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  return s;
}

// ---- status page (GET / on the LAN or USB, no token): what the device is doing, at a glance.
// Read-only and deliberately shallow — no commands, prompts or session ids: anyone on the WiFi can open it,
// and it shows about what the Tidbyt's own screen shows the room.
typedef struct {
  char* p;
  size_t n, cap;
} sbuf_t;

static void sb_put(sbuf_t* b, const char* s, size_t len) {
  if (!b->p) return;
  if (b->n + len + 1 > b->cap) {
    size_t cap = (b->n + len + 1) * 2;
    char* q = realloc(b->p, cap);
    if (!q) {
      free(b->p);
      b->p = NULL;
      return;
    }
    b->p = q;
    b->cap = cap;
  }
  memcpy(b->p + b->n, s, len);
  b->n += len;
  b->p[b->n] = 0;
}
static void sb_s(sbuf_t* b, const char* s) { sb_put(b, s, strlen(s)); }
static void sb_esc(sbuf_t* b, const char* s) {  // HTML-escape text from hooks (project/host/focus are untrusted)
  for (; s && *s; s++) {
    switch (*s) {
      case '<': sb_s(b, "&lt;"); break;
      case '>': sb_s(b, "&gt;"); break;
      case '&': sb_s(b, "&amp;"); break;
      case '"': sb_s(b, "&quot;"); break;
      case '\'': sb_s(b, "&#39;"); break;
      default: sb_put(b, s, 1);
    }
  }
}

static int session_pending(const app_t* app, int si) {
  int n = 0;
  for (int i = 0; i < APP_MAX_PENDING; i++) n += app->pending[i].used && app->pending[i].session == si;
  return n;
}

static char* status_page(const app_t* app) {
  sbuf_t b = {.p = malloc(4096), .cap = 4096};
  if (b.p) b.p[0] = 0;
  char tmp[96];
  sb_s(&b, "<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
           "<meta http-equiv=refresh content=5><title>Claude Tidbyt</title><style>"
           "body{font:15px -apple-system,system-ui,sans-serif;background:#141414;color:#eee;margin:0;padding:20px;max-width:640px}"
           "h1{font-size:20px;color:#e8865a;margin:0 0 4px}.dim{color:#888}.row{display:flex;gap:10px;align-items:baseline;"
           "padding:10px 12px;border-radius:8px;background:#1f1f1f;margin:6px 0}.w{font-weight:700;min-width:90px}"
           ".s{margin-left:auto;font-size:13px}.needs{color:#ff5fd2;font-weight:700}.working{color:#e8865a}.done{color:#5fd787}"
           "code{color:#9cdcfe}</style></head><body><h1>&#10040; Claude Tidbyt</h1><div class=dim>");
  snprintf(tmp, sizeof(tmp), "v%s &middot; showing <b>%s</b> &middot; ", APP_VERSION, app_view_name(app->view));
  sb_s(&b, tmp);
  if (app->net_ip[0]) {
    sb_s(&b, "WiFi <code>");
    sb_esc(&b, app->net_ip);
    sb_s(&b, "</code>");
    if (app->wifi_ssid[0]) {
      sb_s(&b, " on ");
      sb_esc(&b, app->wifi_ssid);
    }
  } else {
    sb_s(&b, "WiFi ");
    sb_esc(&b, app->net_state[0] ? app->net_state : "off");
  }
  sb_s(&b, " &middot; USB link</div><h2 style='font-size:15px;margin:18px 0 6px'>Claude sessions</h2>");
  int shown = 0;
  for (int i = 0; i < APP_MAX_SESSIONS; i++) {
    const session_t* s = &app->sessions[i];
    if (!s->used) continue;
    shown++;
    int np = session_pending(app, i);
    const char* st = app_status_name(s->status);
    const char* cls = np ? "needs" : (s->status == SESS_THINKING || s->status == SESS_TOOL) ? "working" : s->status == SESS_DONE ? "done" : "dim";
    sb_s(&b, "<div class=row><span class=w>");
    if (s->focus[0]) sb_esc(&b, s->focus);
    else sb_s(&b, "&#8212;");
    sb_s(&b, "</span><span>");
    sb_esc(&b, s->project[0] ? s->project : "?");
    sb_s(&b, " <span class=dim>@ ");
    sb_esc(&b, s->host);
    sb_s(&b, "</span></span><span class='s ");
    sb_s(&b, cls);
    sb_s(&b, "'>");
    if (np) snprintf(tmp, sizeof(tmp), "needs you (%d)", np);
    else snprintf(tmp, sizeof(tmp), "%s", st);
    sb_s(&b, tmp);
    sb_s(&b, "</span></div>");
  }
  // The name follows the Tidbyt when its IP changes (and resolves instantly since IPv6 link-local).
  const char* addr = app->net_host[0] ? app->net_host : app->net_ip[0] ? app->net_ip : "claude-tidbyt.local";
  if (!shown) sb_s(&b, "<div class='row dim'>No Claude Code sessions yet.</div>");
  // Connect: a page can't edit a Mac's Claude Code settings, so the button copies a request to paste into
  // Claude Code, which connects itself (tidbyt-connect skill). Never includes the token: this page is public.
  sb_s(&b, "<h2 style='font-size:15px;margin:22px 0 6px'>Connect a Claude Code session</h2>"
           "<div class=row style='display:block'><div class=dim style='margin-bottom:8px'>Paste this into the Claude Code "
           "session you want on the Tidbyt:</div><code id=req style='display:block;white-space:pre-wrap'>"
           "Connect this Claude Code session to my Claude Tidbyt at http://");
  sb_esc(&b, addr);
  sb_s(&b, " using the tidbyt-connect skill.</code><button id=cp style='margin-top:10px;padding:8px 14px;border:0;"
           "border-radius:6px;background:#e8865a;color:#111;font-weight:700;cursor:pointer'>Copy</button></div>"
           "<script>document.getElementById('cp').onclick=function(){var t=document.getElementById('req').textContent,"
           "b=this,done=function(){b.textContent='Copied \u2713';setTimeout(function(){b.textContent='Copy'},2000)};"
           "if(navigator.clipboard&&window.isSecureContext){navigator.clipboard.writeText(t).then(done);return}"
           "var a=document.createElement('textarea');a.value=t;document.body.appendChild(a);a.select();"
           "try{document.execCommand('copy');done()}catch(e){}document.body.removeChild(a)}</script>");
  // Computers approved on the controller (names only, never tokens).
  sb_s(&b, "<h2 style='font-size:15px;margin:22px 0 6px'>Computers</h2>");
  int nc = 0;
  for (int i = 0; i < APP_MAX_CLIENTS; i++) {
    if (!app->clients[i].used) continue;
    sb_s(&b, "<div class=row>");
    sb_esc(&b, app->clients[i].name);
    sb_s(&b, "</div>");
    nc++;
  }
  if (!nc) sb_s(&b, "<div class='row dim'>None approved yet.</div>");
  sb_s(&b, "<div class=dim style='font-size:12px;margin-top:4px'>A computer asks to connect, you press \u2715 on the "
           "controller. Remove one: PS \u2192 COMPUTERS.</div>");
  // Endpoints: what this Tidbyt serves. The token is never on this page (anyone on the network can open it).
  static const char* const EP[][3] = {
      {"/", "this page", "open"},
      {"/mcp", "MCP server (tools: status, set_focus)", "token"},
      {"/hooks", "Claude Code hooks: session status", "token"},
      {"/hooks/decide", "Claude Code hooks: permissions, questions, wait-for-me", "token"},
      {"/api/v1/health", "version, WiFi, sessions (more with the token)", "open"},
      {"/api/v1/pair", "ask to connect (POST {name}); approve with \u2715 on the controller", "open"},
      {"/api/v1/state", "sessions + prompts as JSON", "token"},
      {"/api/v1/focus", "set a session's word (POST)", "token"},
      {"/api/v1/input", "press a controller button (POST)", "token"},
      {"/api/v1/screen.ppm", "the 64x32 screen as an image", "token"},
      {"/api/v1/reset", "forget all sessions (POST)", "token"},
  };
  sb_s(&b, "<h2 style='font-size:15px;margin:22px 0 6px'>Endpoints</h2><div class=row style='display:block;font-size:13px'>");
  for (size_t i = 0; i < sizeof(EP) / sizeof(EP[0]); i++) {
    sb_s(&b, "<div style='display:flex;gap:12px;padding:2px 0'><code style='min-width:150px'>");
    sb_s(&b, EP[i][0]);
    sb_s(&b, "</code><span style='flex:1'>");
    sb_s(&b, EP[i][1]);
    sb_s(&b, "</span><span class=dim>");
    sb_s(&b, EP[i][2]);
    sb_s(&b, "</span></div>");
  }
  sb_s(&b, "<div class=dim style='margin-top:10px'>Add the MCP server on a Mac (token: <code>.device-token</code> in the "
           "repo until on-screen pairing lands):</div><code style='display:block;white-space:pre-wrap;margin-top:4px'>"
           "claude mcp add --transport http --scope user tidbyt http://");
  sb_esc(&b, addr);
  sb_s(&b, "/mcp --header \"X-Tidbyt-Token: &lt;token&gt;\"</code>"
           "<div class=dim style='margin-top:8px'>Token-protected endpoints need the <code>X-Tidbyt-Token</code> header. "
           "WiFi can't be changed from here.</div></div>");
  sb_s(&b, "<p class=dim style='font-size:12px;margin-top:20px'>Read-only overview.</p></body></html>");
  return b.p;
}

static void handle_hook(app_t* app, const http_req_t* req, bool decide, uint32_t now, fx_list_t* fx) {
  // static: a hook_t is ~1.9 KB and the core runs on one small task (device: shell, 10 KB). Not re-entrant:
  // nothing in app_on_hook calls back into the router.
  CORE_PSRAM_BSS static hook_t h;
  const char* err = NULL;
  if (hook_parse(req->body, req->body_len, &h, &err)) {
    reply_error(fx, req->req_id, 400, err);
    return;
  }
  app_on_hook(app, &h, req->host, req->req_id, decide, now, fx);
  hook_free(&h);
}

static void handle_input(app_t* app, const http_req_t* req, uint32_t now, fx_list_t* fx) {
  cJSON* root = cJSON_ParseWithLength(req->body ? req->body : "", req->body_len);
  const cJSON* b = cJSON_GetObjectItemCaseSensitive(root, "button");
  uint32_t bit = router_button_from_name(cJSON_IsString(b) ? b->valuestring : NULL);
  uint32_t held = bit;
  const cJSON* h;
  cJSON_ArrayForEach(h, cJSON_GetObjectItemCaseSensitive(root, "hold")) {
    if (cJSON_IsString(h)) held |= router_button_from_name(h->valuestring);
  }
  cJSON_Delete(root);
  if (!bit) {
    reply_error(fx, req->req_id, 400, "unknown or missing button");
    return;
  }
  app_on_press(app, (button_t)bit, held, now, fx);
  app->held = 0;  // injected presses are momentary
  reply_json(fx, req->req_id, 200, dup_str("{\"ok\":true}"));
}

// POST /api/v1/focus {"session_id": "...", "label": "TESTS"}  — label "" clears it.
static void handle_focus(app_t* app, const http_req_t* req, uint32_t now, fx_list_t* fx) {
  cJSON* root = cJSON_ParseWithLength(req->body ? req->body : "", req->body_len);
  const cJSON* id = cJSON_GetObjectItemCaseSensitive(root, "session_id");
  const cJSON* label = cJSON_GetObjectItemCaseSensitive(root, "label");
  if (!cJSON_IsString(id) || !id->valuestring[0] || !cJSON_IsString(label)) {
    cJSON_Delete(root);
    reply_error(fx, req->req_id, 400, "need {session_id, label}");
    return;
  }
  int si = app_set_focus(app, req->host, id->valuestring, label->valuestring, now);
  cJSON_Delete(root);
  if (si < 0) {
    reply_error(fx, req->req_id, 503, "no room for another session");
    return;
  }
  cJSON* out = cJSON_CreateObject();
  cJSON_AddBoolToObject(out, "ok", true);
  cJSON_AddStringToObject(out, "focus", app->sessions[si].focus);
  cJSON_AddStringToObject(out, "project", app->sessions[si].project);
  char* body = cJSON_PrintUnformatted(out);
  cJSON_Delete(out);
  reply_json(fx, req->req_id, 200, body);
}

// GET /api/v1/wifi — setup page status: no secrets (the saved password is never readable).
static char* wifi_json(const app_t* app) {
  cJSON* root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "state", app->net_state);
  cJSON_AddStringToObject(root, "ip", app->net_ip);
  cJSON_AddStringToObject(root, "host", app->net_host);
  cJSON_AddStringToObject(root, "saved", app->wifi_ssid);
  cJSON_AddStringToObject(root, "join", app->join_state);
  cJSON_AddStringToObject(root, "join_ssid", app->join_ssid);
  cJSON* nets = cJSON_AddArrayToObject(root, "networks");
  for (int i = 0; i < app->n_scan; i++) {
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "ssid", app->scan[i].ssid);
    cJSON_AddNumberToObject(o, "rssi", app->scan[i].rssi);
    cJSON_AddBoolToObject(o, "secure", app->scan[i].secure);
    cJSON_AddItemToArray(nets, o);
  }
  char* s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  return s;
}

// POST /api/v1/wifi {"ssid": "...", "password": "..."} — setup network or USB only. Never logs the password.
static void handle_wifi_join(app_t* app, const http_req_t* req, fx_list_t* fx) {
  cJSON* root = cJSON_ParseWithLength(req->body ? req->body : "", req->body_len);
  const cJSON* ssid = cJSON_GetObjectItemCaseSensitive(root, "ssid");
  const cJSON* pw = cJSON_GetObjectItemCaseSensitive(root, "password");
  size_t sl = cJSON_IsString(ssid) ? strlen(ssid->valuestring) : 0;
  size_t pl = cJSON_IsString(pw) ? strlen(pw->valuestring) : 0;
  // A password that isn't a JSON string ({"password": 12345678}) is an error, not "open network".
  if (!sl || sl > 32 || (pw && !cJSON_IsString(pw) && !cJSON_IsNull(pw)) || pl > 63 || (pl && pl < 8)) {
    cJSON_Delete(root);
    reply_error(fx, req->req_id, 400, "need ssid (1-32 chars) and password (empty, or 8-63 chars)");
    return;
  }
  app_wifi_join(app, ssid->valuestring, pl ? pw->valuestring : "", fx);
  if (pl) memset(pw->valuestring, 0, pl);  // don't leave the password in the parse tree's memory
  cJSON_Delete(root);
  reply_json(fx, req->req_id, 200, dup_str("{\"ok\":true,\"join\":\"joining\"}"));
}

static void handle_screen(const app_t* app, const http_req_t* req, uint32_t now, fx_list_t* fx) {
  fb_t* fb = malloc(sizeof(fb_t));
  uint8_t* out = malloc(FB_BYTES + 32);
  if (!fb || !out) {
    free(fb);
    free(out);
    reply_error(fx, req->req_id, 500, "out of memory");
    return;
  }
  app_render(app, fb, now);
  size_t n = fb_to_ppm(fb, out, FB_BYTES + 32);
  free(fb);
  fx_push_reply(fx, req->req_id, 200, "image/x-portable-pixmap", (char*)out, n);
}

void router_handle(app_t* app, const http_req_t* req, uint32_t now, fx_list_t* fx) {
  const bool get = !strcmp(req->method, "GET"), post = !strcmp(req->method, "POST");
  LOG_I(TAG, "req %u %s %s (%u bytes) host=%s%s", (unsigned)req->req_id, req->method, req->path,
        (unsigned)req->body_len, req->host ? req->host : "-", req->trusted ? " [trusted link]" : "");
  const bool authed = is_authed(app, req);
  if (get && !strcmp(req->path, "/api/v1/health")) {
    reply_json(fx, req->req_id, 200, health_json(app, now, authed && !req->setup_link));
    return;
  }
  // WiFi setup (§4c): the page + its API live on the setup network (and the USB cable), nowhere else.
  const bool setup_ok = req->setup_link || req->trusted;
  if (get && (!strcmp(req->path, "/setup") || (req->setup_link && !strcmp(req->path, "/")))) {
    if (!setup_ok) {
      reply_error(fx, req->req_id, 403, "WiFi setup only works from the Tidbyt's own setup network (Home > NETWORK)");
      return;
    }
    fx_push_reply(fx, req->req_id, 200, "text/html; charset=utf-8", dup_str(SETUP_PAGE_HTML), strlen(SETUP_PAGE_HTML));
    return;
  }
  if (!strcmp(req->path, "/api/v1/wifi")) {
    if (get && (setup_ok || authed)) reply_json(fx, req->req_id, 200, wifi_json(app));
    else if (post && setup_ok) handle_wifi_join(app, req, fx);
    else if (post) {
      LOG_W(TAG, "req %u: WiFi change refused over the LAN (setup network / USB only)", (unsigned)req->req_id);
      reply_error(fx, req->req_id, 403, "WiFi can only be changed from the Tidbyt's own setup network");
    } else reply_error(fx, req->req_id, 401, "unauthorized");
    return;
  }
  // Pairing (no token: this is how a computer gets one). Never from the setup network.
  if (!strcmp(req->path, "/api/v1/pair") && post && !req->setup_link) {
    cJSON* root = cJSON_ParseWithLength(req->body ? req->body : "", req->body_len);
    const char* name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "name"));
    char out[160];
    int st = pair_start(app, name ? name : (req->host ? req->host : ""), now, out, sizeof(out));
    cJSON_Delete(root);
    reply_json(fx, req->req_id, st, dup_str(out));
    return;
  }
  if (!strncmp(req->path, "/api/v1/pair/", 13) && get && !req->setup_link) {
    char out[160];
    int st = pair_poll(app, req->path + 13, now, out, sizeof(out), fx);
    reply_json(fx, req->req_id, st, dup_str(out));
    memset(out, 0, sizeof(out));  // may have held the token
    return;
  }
  if (!strcmp(req->path, "/mcp") && !req->setup_link) {  // MCP server (Streamable HTTP, JSON replies, no SSE)
    if (!authed) {
      reply_error(fx, req->req_id, 401, "unauthorized: add the MCP server with --header \"X-Tidbyt-Token: …\"");
      return;
    }
    if (!post) {
      reply_error(fx, req->req_id, 405, "POST JSON-RPC to /mcp (no SSE stream)");
      return;
    }
    int st = 200;
    char* out = mcp_handle(app, req->host ? req->host : "", req->body, req->body_len, now, &st);
    if (st == 202) fx_push_reply(fx, req->req_id, 202, "application/json", dup_str(""), 0);
    else reply_json(fx, req->req_id, st, out);
    return;
  }
  // status page: LAN + USB, no token. Not on the setup network (only WiFi setup answers there; "/" is the setup page).
  if (web_handle(app, req, authed, now, fx)) return;  // browser pages + their endpoints (core/web.c)
  if (get && !req->setup_link && !strcmp(req->path, "/status")) {  // the older server-built overview
    char* html = status_page(app);
    if (!html) {
      reply_error(fx, req->req_id, 503, "out of memory");
      return;
    }
    fx_push_reply(fx, req->req_id, 200, "text/html; charset=utf-8", html, strlen(html));
    return;
  }
  if (req->setup_link) {  // nothing else is reachable from the setup network
    LOG_W(TAG, "req %u %s %s over the setup network → 403", (unsigned)req->req_id, req->method, req->path);
    reply_error(fx, req->req_id, 403, "only WiFi setup is available on this network: open /setup");
    return;
  }
  if (!authed) {  // never parked, never shown: Claude Code falls back to its terminal prompt
    LOG_W(TAG, "req %u %s %s from host=%s: %s token → 401", (unsigned)req->req_id, req->method, req->path,
          req->host ? req->host : "-", req->token ? "wrong" : "no");
    reply_error(fx, req->req_id, 401, "unauthorized");
    return;
  }
  if (post && !strcmp(req->path, "/hooks")) handle_hook(app, req, false, now, fx);
  else if (post && !strcmp(req->path, "/hooks/decide")) handle_hook(app, req, true, now, fx);
  else if (post && !strcmp(req->path, "/api/v1/input")) handle_input(app, req, now, fx);
  else if (post && !strcmp(req->path, "/api/v1/focus")) handle_focus(app, req, now, fx);
  else if (get && !strcmp(req->path, "/api/v1/state")) reply_json(fx, req->req_id, 200, state_json(app));
  else if (post && !strcmp(req->path, "/api/v1/reset")) {
    app_clear(app, fx);
    reply_json(fx, req->req_id, 200, dup_str("{\"ok\":true}"));
  }
  else if (get && !strcmp(req->path, "/api/v1/screen.ppm")) handle_screen(app, req, now, fx);
  else reply_error(fx, req->req_id, 404, "not found");
}
