// Computers connect by asking, and you approve on the controller (no token copied by hand):
//   POST /api/v1/pair {"name": "Chriss-MacBook-Air"}  → 202 {"pair_id", "code"}   (no token needed)
//   the Tidbyt shows CONNECT <NAME>? CODE 1234  ✕ YES ○ NO  on top of everything
//   GET /api/v1/pair/<pair_id> → {"state":"waiting"} … {"state":"approved","token":"…"} (once) | denied | expired
// Each computer gets its own token; PS → COMPUTERS lists them and removes one. Pure C.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "core/app.h"

int pair_start(app_t* app, const char* name, uint32_t now, char* out, size_t n);       // HTTP status; JSON in out
int pair_poll(app_t* app, const char* id, uint32_t now, char* out, size_t n, fx_list_t* fx);
bool pair_waiting(const app_t* app);                       // the CONNECT? screen is up
void pair_press(app_t* app, button_t b, uint32_t now, fx_list_t* fx);  // ✕ yes, ○ no, others ignored
void pair_tick(app_t* app, uint32_t now);
int pair_client_for_token(const app_t* app, const char* token);  // index, or -1
int pair_client_count(const app_t* app);
void pair_forget(app_t* app, int idx, fx_list_t* fx);
void pair_load(app_t* app, const client_t* clients, int n);  // shell, at boot
// A request carried this token: if it is an approved computer, remember when (the web page's "last seen"), what for
// (/hooks… = Claude Code, anything else = the web page) and the host its hooks name. RAM only.
void pair_touch(app_t* app, const char* token, const char* host, const char* path, uint32_t now);
// A computer's new name: trimmed, 1..APP_CLIENT_NAME_MAX printable ASCII characters (else false, nothing changes).
bool pair_name_ok(const char* in, char* out, size_t n);
// Rename the computer in slot idx (the page or the Tidbyt); saved with FX_CLIENTS_SAVE. false = no such / bad name.
bool pair_rename(app_t* app, int idx, const char* name, fx_list_t* fx);
