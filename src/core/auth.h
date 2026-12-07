#pragma once
#include <stdbool.h>

#include "core/app.h"
#include "core/router.h"

// true: trusted link (USB), no token configured (dev sim), an approved computer's token, or the baked-in token.
bool auth_request_ok(const app_t* app, const http_req_t* req);
