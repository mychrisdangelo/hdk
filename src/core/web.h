// Browser pages + the endpoints behind them (pure C):
//   GET  /, /claude, /admin      the page (one static file; home · Claude page · admin)
//   GET  /api/v1/home            public summary: version, WiFi, sessions (no commands), computers, controller
//   POST /api/v1/answer          {seq, allow}: YES / NO on a waiting permission prompt      (token)
//   POST /api/v1/computers/forget {index} | {"self":true}: remove a computer (the page, or the computer
//                                itself when it uninstalls, with its own token)                (token)
//   GET  /connect.md, /connect.py  what Claude Code follows / runs to connect a computer (no repo needed)
// Never from the setup network. Returns true if it handled the request.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/app.h"
#include "core/router.h"

bool web_handle(app_t* app, const http_req_t* req, bool authed, uint32_t now, fx_list_t* fx);
