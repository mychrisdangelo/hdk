// HTTP API v1, transport-agnostic: the shell (sim sockets, esp_http_server, USB bridge) builds an
// http_req_t, calls router_handle, then executes fx (replies may arrive later for parked requests).
//
// Setup network (req->setup_link): only GET /setup (also /), GET+POST /api/v1/wifi and health; no token —
// joining it needed the password shown on the Tidbyt's screen. Changing WiFi is never possible from the LAN.
//
// Auth: when app->token is set, every untrusted request except GET /api/v1/health needs X-Tidbyt-Token.
// Without it: 401 at once (hooks are never parked or shown), and health is reduced to {ok,name,api,version}.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/app.h"

typedef struct {
  const char* method;  // "GET" / "POST"
  const char* path;    // without query string
  const char* body;
  size_t body_len;
  const char* token;   // X-Tidbyt-Token header, NULL if absent
  const char* host;    // X-Tidbyt-Host header (machine label), NULL if absent
  uint32_t req_id;     // unique per request, assigned by the shell
  bool trusted;        // came over a trusted link (USB tether): no token needed. WiFi/LAN is never trusted.
  bool setup_link;     // came over the Tidbyt's own WiFi setup network (§4c): only /setup + /api/v1/wifi answer
  bool secure;         // came over HTTPS (the Tidbyt's own key): pinned pairing; still allowed when HTTPS ONLY is on
} http_req_t;

// Largest request body a transport accepts (bigger → 413; hook bodies are trimmed first, see core/jsontrim.h).
#define HTTP_MAX_BODY (1024u * 1024u)

void router_handle(app_t* app, const http_req_t* req, uint32_t now_ms, fx_list_t* fx);
// "cross" → BTN_CROSS etc. Returns 0 if unknown.
uint32_t router_button_from_name(const char* name);
