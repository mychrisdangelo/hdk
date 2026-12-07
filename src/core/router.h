// HTTP API v1, transport-agnostic: the shell (sim sockets, esp_http_server, USB bridge) builds an
// http_req_t, calls router_handle, then executes fx (replies may arrive later for parked requests).
#pragma once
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
} http_req_t;

void router_handle(app_t* app, const http_req_t* req, uint32_t now_ms, fx_list_t* fx);
// "cross" → BTN_CROSS etc. Returns 0 if unknown.
uint32_t router_button_from_name(const char* name);
