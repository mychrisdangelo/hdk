// Who may call what (see router.h for the rules): the USB cable is trusted; on the network a request needs
// a computer's own token (approved on the controller, core/pairing.c) or the developer token baked in at flash.
#include "core/auth.h"

#include <string.h>

#include "core/pairing.h"

// Constant-time compare (no early exit on the first wrong byte).
static bool token_eq(const char* a, const char* b) {
  size_t na = strlen(a), nb = strlen(b);
  unsigned char d = (unsigned char)(na != nb);
  for (size_t i = 0; i < nb; i++) d |= (unsigned char)(a[i < na ? i : 0] ^ b[i]);
  return d == 0;
}

bool auth_request_ok(const app_t* app, const http_req_t* req) {
  if (req->trusted || !app->token[0]) return true;  // USB tether, or a dev sim without a token
  if (!req->token) return false;
  if (pair_client_for_token(app, req->token) >= 0) return true;  // a computer approved on the controller
  return token_eq(req->token, app->token);  // the developer token baked in at flash time
}
