// JSON documents of the HTTP API. Each returns a malloc'd string (NULL on OOM); the caller replies with it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/app.h"

// authed=false: the public "are you there?" form {ok,name,api,version,auth,authed:false,pair}.
char* api_health_json(const app_t* app, uint32_t now, bool authed);
char* api_state_json(const app_t* app);  // sessions, prompts, view, menu row + path, controller (token)
char* api_wifi_json(const app_t* app);   // setup page status; never a password
// GET /api/v1/tls: the key pin, HTTPS ONLY, handshake stats, each computer's link ("https"/"http"/"both"/"") and
// the ones still using plain HTTP since restart.
char* api_tls_json(const app_t* app);
const char* api_client_link(const app_t* app, int slot);
