#include "core/mcp.h"

#include <cJSON.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"

static const char* TAG = "mcp";
#define MCP_PROTOCOL "2025-06-18"  // used if the client doesn't say; otherwise we echo the client's version

static char* finish(cJSON* root) {
  char* s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  return s;
}

static cJSON* envelope(const cJSON* id) {
  cJSON* r = cJSON_CreateObject();
  cJSON_AddStringToObject(r, "jsonrpc", "2.0");
  cJSON_AddItemToObject(r, "id", id ? cJSON_Duplicate(id, 1) : cJSON_CreateNull());
  return r;
}

static char* rpc_error(const cJSON* id, int code, const char* msg) {
  cJSON* r = envelope(id);
  cJSON* e = cJSON_AddObjectToObject(r, "error");
  cJSON_AddNumberToObject(e, "code", code);
  cJSON_AddStringToObject(e, "message", msg);
  LOG_W(TAG, "error %d: %s", code, msg);
  return finish(r);
}

static char* tool_result(const cJSON* id, const char* text, int is_error) {
  cJSON* r = envelope(id);
  cJSON* res = cJSON_AddObjectToObject(r, "result");
  cJSON* content = cJSON_AddArrayToObject(res, "content");
  cJSON* t = cJSON_CreateObject();
  cJSON_AddStringToObject(t, "type", "text");
  cJSON_AddStringToObject(t, "text", text);
  cJSON_AddItemToArray(content, t);
  if (is_error) cJSON_AddBoolToObject(res, "isError", 1);
  return finish(r);
}

static void add_tool(cJSON* tools, const char* name, const char* desc, cJSON* props, const char* required) {
  cJSON* t = cJSON_CreateObject();
  cJSON_AddStringToObject(t, "name", name);
  cJSON_AddStringToObject(t, "description", desc);
  cJSON* schema = cJSON_AddObjectToObject(t, "inputSchema");
  cJSON_AddStringToObject(schema, "type", "object");
  cJSON_AddItemToObject(schema, "properties", props ? props : cJSON_CreateObject());
  if (required) {
    cJSON* req = cJSON_AddArrayToObject(schema, "required");
    cJSON_AddItemToArray(req, cJSON_CreateString(required));
  }
  cJSON_AddItemToArray(tools, t);
}

static cJSON* str_prop(const char* desc) {
  cJSON* p = cJSON_CreateObject();
  cJSON_AddStringToObject(p, "type", "string");
  cJSON_AddStringToObject(p, "description", desc);
  return p;
}

static char* tools_list(const cJSON* id) {
  cJSON* r = envelope(id);
  cJSON* tools = cJSON_AddArrayToObject(cJSON_AddObjectToObject(r, "result"), "tools");
  add_tool(tools, "status",
           "What the Claude Tidbyt (a 64x32 LED display + game controller across the room) is doing: current app, "
           "network, and every connected Claude Code session with its focus word and status.",
           NULL, NULL);
  cJSON* fp = cJSON_CreateObject();
  cJSON_AddItemToObject(fp, "label", str_prop("Short word for what this session is working on, e.g. TESTS, CLI, "
                                              "WINDOWS (max 16 chars, shown in capitals). Empty string clears it."));
  cJSON_AddItemToObject(fp, "session_id", str_prop("Optional: the Claude Code session id. Leave it out to mean the "
                                                   "session making this call."));
  add_tool(tools, "set_focus",
           "Set the big word the Tidbyt shows for THIS Claude Code session, so the user can see from across the room "
           "what it is working on. Use when the user asks to set/change/clear the Tidbyt word, focus or label.",
           fp, "label");
  return finish(r);
}

// The session calling us: its PreToolUse hook for this very tool just arrived, so it's the one (on this host)
// whose current tool is ours, most recently updated.
static int calling_session(const app_t* app, const char* host, const char* tool) {
  int best = -1;
  for (int pass = 0; pass < 2 && best < 0; pass++) {  // pass 0: same host only; pass 1: any host
    for (int i = 0; i < APP_MAX_SESSIONS; i++) {
      const session_t* s = &app->sessions[i];
      if (!s->used || strncmp(s->tool, tool, strlen(s->tool) < strlen(tool) ? strlen(s->tool) : strlen(tool)) || !s->tool[0])
        continue;
      if (!pass && host[0] && strncmp(s->host, host, sizeof(s->host) - 1)) continue;  // stored host is truncated
      if (best < 0 || s->updated_ms > app->sessions[best].updated_ms) best = i;
    }
  }
  return best;
}

static void status_text(const app_t* app, char* out, size_t n) {
  size_t k = 0;
  k += (size_t)snprintf(out + k, n - k, "Claude Tidbyt %s. Showing: %s. WiFi: %s%s%s.\n", APP_VERSION,
                        app_view_name(app->view), app->net_ip[0] ? app->net_ip : (app->net_state[0] ? app->net_state : "off"),
                        app->wifi_ssid[0] ? " on " : "", app->wifi_ssid);
  int shown = 0;
  for (int i = 0; i < APP_MAX_SESSIONS && k < n; i++) {
    const session_t* s = &app->sessions[i];
    if (!s->used) continue;
    int waiting = 0;
    for (int p = 0; p < APP_MAX_PENDING; p++) waiting += app->pending[p].used && app->pending[p].session == i;
    k += (size_t)snprintf(out + k, n - k, "- %s @ %s: %s%s%s%s\n", s->project[0] ? s->project : "?", s->host,
                          app_status_name(s->status), s->focus[0] ? ", word " : "", s->focus,
                          waiting ? ", waiting for a button press" : "");
    shown++;
  }
  if (!shown && k < n) snprintf(out + k, n - k, "No Claude Code sessions connected (hooks not installed?).\n");
}

static char* tools_call(app_t* app, const char* host, const cJSON* id, const cJSON* params, uint32_t now) {
  const char* name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "name"));
  const cJSON* args = cJSON_GetObjectItemCaseSensitive(params, "arguments");
  if (!name) return rpc_error(id, -32602, "tools/call needs a tool name");
  LOG_I(TAG, "tools/call %s (host %s)", name, host[0] ? host : "-");
  if (!strcmp(name, "status")) {
    CORE_PSRAM_BSS static char text[1536];  // static: keep the shell task's stack small
    status_text(app, text, sizeof(text));
    return tool_result(id, text, 0);
  }
  if (!strcmp(name, "set_focus")) {
    const char* label = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(args, "label"));
    const char* sid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(args, "session_id"));
    if (!label) return tool_result(id, "label is required (a short word; empty string clears it)", 1);
    int si = -1;
    if (sid && sid[0]) {
      si = app_set_focus(app, host[0] ? host : "local", sid, label, now);
    } else {
      int me = calling_session(app, host, "mcp__tidbyt__set_focus");
      if (me < 0)
        return tool_result(id, "Couldn't tell which session is calling: this session's hooks don't reach the Tidbyt. "
                                "Connect them (tidbyt-connect), or pass session_id.", 1);
      si = app_set_focus(app, app->sessions[me].host, app->sessions[me].id, label, now);
    }
    if (si < 0) return tool_result(id, "couldn't set the word (bad session id?)", 1);
    const session_t* s = &app->sessions[si];
    char text[160];
    if (s->focus[0]) snprintf(text, sizeof(text), "The Tidbyt now shows %s for %s @ %s.", s->focus, s->project[0] ? s->project : "this session", s->host);
    else snprintf(text, sizeof(text), "Cleared: the Tidbyt shows its spinner words again for %s @ %s.", s->project[0] ? s->project : "this session", s->host);
    return tool_result(id, text, 0);
  }
  return rpc_error(id, -32602, "unknown tool");
}

char* mcp_handle(app_t* app, const char* host, const char* body, size_t len, uint32_t now, int* status) {
  *status = 200;
  if (!host) host = "";
  cJSON* req = cJSON_ParseWithLength(body ? body : "", len);
  if (!req || !cJSON_IsObject(req)) {
    cJSON_Delete(req);
    return rpc_error(NULL, -32700, "parse error (send one JSON-RPC object)");
  }
  const cJSON* id = cJSON_GetObjectItemCaseSensitive(req, "id");
  const char* method = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req, "method"));
  const cJSON* params = cJSON_GetObjectItemCaseSensitive(req, "params");
  char* out = NULL;
  if (!method) {
    out = id ? rpc_error(id, -32600, "missing method") : NULL;  // a response from the client: nothing to say
    if (!out) *status = 202;
  } else if (!id) {  // notification (notifications/initialized, cancelled, …)
    LOG_I(TAG, "notification %s", method);
    *status = 202;
  } else if (!strcmp(method, "initialize")) {
    const char* pv = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "protocolVersion"));
    cJSON* r = envelope(id);
    cJSON* res = cJSON_AddObjectToObject(r, "result");
    cJSON_AddStringToObject(res, "protocolVersion", pv ? pv : MCP_PROTOCOL);
    cJSON_AddObjectToObject(cJSON_AddObjectToObject(res, "capabilities"), "tools");
    cJSON* si = cJSON_AddObjectToObject(res, "serverInfo");
    cJSON_AddStringToObject(si, "name", "claude-tidbyt");
    cJSON_AddStringToObject(si, "version", APP_VERSION);
    cJSON_AddStringToObject(res, "instructions",
                            "The Claude Tidbyt is the user's LED display + game controller for Claude Code. "
                            "set_focus puts a word for this session on it; status says what it shows.");
    LOG_I(TAG, "initialize (client protocol %s, host %s)", pv ? pv : "?", host[0] ? host : "-");
    out = finish(r);
  } else if (!strcmp(method, "ping")) {
    cJSON* r = envelope(id);
    cJSON_AddObjectToObject(r, "result");
    out = finish(r);
  } else if (!strcmp(method, "tools/list")) {
    out = tools_list(id);
  } else if (!strcmp(method, "tools/call")) {
    out = tools_call(app, host, id, params, now);
  } else {
    out = rpc_error(id, -32601, "method not found");
  }
  cJSON_Delete(req);
  return out;
}
