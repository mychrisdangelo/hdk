// MCP server on the Tidbyt (Streamable HTTP transport, JSON responses only — no SSE): POST /mcp, JSON-RPC 2.0.
// Claude Code adds it once per machine:
//   claude mcp add --transport http --scope user tidbyt http://claude-tidbyt.local/mcp --header "X-Tidbyt-Token: …"
// Tools: status, set_focus. Pure C (sim + tests + device). Auth is the router's (same token as the rest of the API).
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "core/app.h"

// Handles one JSON-RPC message. Returns a malloc'd JSON reply and sets *status (200), or NULL with *status = 202
// for notifications (no reply body). `host` = X-Tidbyt-Host of the caller ("" if absent).
char* mcp_handle(app_t* app, const char* host, const char* body, size_t len, uint32_t now, int* status);
