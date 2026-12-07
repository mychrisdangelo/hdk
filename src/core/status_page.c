// The server-built overview page (GET /status). Moved verbatim out of router.c; the browser pages live in web.c.
#include "core/status_page.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"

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

char* status_page_html(const app_t* app) {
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
