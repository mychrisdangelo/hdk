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
// Pinned pairing (HTTPS only; the computer learns the Tidbyt's key from the TLS handshake, nothing else):
//   POST /api/v1/pair {"name", "commit": hex SHA-256(nc)}  → 202 {"pair_id", "nonce": nd, "pinned": true}
//   POST /api/v1/pair/<pair_id> {"reveal": nc}             → 200 {"state":"waiting","code"}  (then poll as above)
// nc / nd: 32 hex each. code = pair_code_pinned(pin, nc, nd): both ends compute it, each with the key pin IT saw.
// The computer commits to nc before it sees nd, so a machine in the middle (its own key, its own pin) must pick its
// nonce blind: the two screens match only by a 1-in-10000 guess, and ○ on the Tidbyt ends the attempt.
int pair_start_pinned(app_t* app, const char* name, const char* commit, uint32_t now, char* out, size_t n);
int pair_reveal(app_t* app, const char* id, const char* reveal, uint32_t now, char* out, size_t n);
// DELETE /api/v1/pair/<pair_id> (HTTPS): the computer withdraws its request (the code it was given didn't match, or
// it gave up). The CONNECT? screen goes away. 200, or 404 for an unknown / finished request.
int pair_cancel(app_t* app, const char* id, char* out, size_t n);
// "tidbyt-pair-v1|<pin>|<nc>|<nd>" → SHA-256 → first 4 bytes big-endian mod 10000, as 4 digits (out: 5 bytes).
void pair_code_pinned(const char* pin, const char* nc, const char* nd, char out[5]);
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
// …and over which link it came (CLIENT_VIA_HTTP / CLIENT_VIA_HTTPS), for the page's "still on HTTP" list. RAM only.
void pair_touch_link(app_t* app, const char* token, bool secure);
// A computer's new name: trimmed, 1..APP_CLIENT_NAME_MAX printable ASCII characters (else false, nothing changes).
bool pair_name_ok(const char* in, char* out, size_t n);
// Rename the computer in slot idx (the page or the Tidbyt); saved with FX_CLIENTS_SAVE. false = no such / bad name.
bool pair_rename(app_t* app, int idx, const char* name, fx_list_t* fx);
