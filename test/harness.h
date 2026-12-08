// Shared harness for the core test suites (test_app, test_router): one app, driven exactly like the shells
// drive it — HTTP requests through router_handle, button presses through app_on_press, time through `now`.
// Each suite includes this once (it defines Unity's setUp/tearDown).
#pragma once
#include <cJSON.h>
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "core/router.h"
#include "fixture.h"
#include "golden.h"

static app_t app;
static fx_list_t fx;
static uint32_t now, next_id;

void setUp(void) {
  now = 1000;
  next_id = 1;
  app_init(&app, now);
  fx.n = 0;
}
void tearDown(void) { fx_free(&fx); }

// The full request: every field the shells set. Returns req_id; effects accumulate in fx.
static inline uint32_t send(const char* method, const char* path, const char* body, const char* host, const char* token,
                     bool trusted, bool setup_link) {
  http_req_t r = {.method = method, .path = path, .body = body, .body_len = body ? strlen(body) : 0, .host = host,
                  .token = token, .req_id = next_id++, .trusted = trusted, .setup_link = setup_link};
  router_handle(&app, &r, now, &fx);
  return r.req_id;
}

// POST test/fixtures/<name>.json to path as machine `host`.
static inline uint32_t post(const char* path, const char* name, const char* host) {
  size_t n;
  char* body = fixture(name, &n);
  http_req_t r = {.method = "POST", .path = path, .body = body, .body_len = n, .host = host, .req_id = next_id++};
  router_handle(&app, &r, now, &fx);
  free(body);
  return r.req_id;
}
static inline uint32_t post_json(const char* path, const char* body, const char* host) {
  return send("POST", path, body, host, NULL, false, false);
}
static inline uint32_t request(const char* method, const char* path, const char* body, const char* token) {
  return send(method, path, body, NULL, token, false, false);
}
static inline uint32_t request_trusted(const char* method, const char* path, const char* body) {
  return send(method, path, body, NULL, NULL, true, false);
}
static inline uint32_t req_link(const char* method, const char* path, const char* body, bool setup_link, bool trusted) {
  return send(method, path, body, NULL, NULL, trusted, setup_link);
}

// A minimal hook body: {"hook_event_name": event, "session_id": sid, "cwd": "/x/proj"} + extra JSON members
// (extra may bring its own "cwd").
static inline uint32_t hook(const char* path, const char* event, const char* sid, const char* host, const char* extra) {
  char body[2048];
  bool own_cwd = extra && strstr(extra, "\"cwd\"");
  snprintf(body, sizeof(body), "{\"hook_event_name\":\"%s\",\"session_id\":\"%s\"%s%s%s}", event, sid,
           own_cwd ? "" : ",\"cwd\":\"/x/proj\"", extra ? "," : "", extra ? extra : "");
  return post_json(path, body, host);
}

static inline bool is_json(const char* s) {
  cJSON* j = cJSON_Parse(s);
  bool ok = j != NULL;
  cJSON_Delete(j);
  return ok;
}

static inline fx_t* reply_for(uint32_t id) {
  for (int i = 0; i < fx.n; i++)
    if (fx.v[i].kind == FX_REPLY && fx.v[i].req_id == id) return &fx.v[i];
  return NULL;
}
static inline int status_of(uint32_t id) {
  fx_t* r = reply_for(id);
  TEST_ASSERT_NOT_NULL_MESSAGE(r, "no reply");
  return r->status;
}
static inline const char* body_of(uint32_t id) {
  fx_t* r = reply_for(id);
  TEST_ASSERT_NOT_NULL_MESSAGE(r, "no reply");
  return r->body;
}
static inline int count_fx(fx_kind_t kind) {
  int n = 0;
  for (int i = 0; i < fx.n; i++) n += fx.v[i].kind == kind;
  return n;
}
static inline fx_t* last_fx(fx_kind_t kind) {
  for (int i = fx.n - 1; i >= 0; i--)
    if (fx.v[i].kind == kind) return &fx.v[i];
  return NULL;
}

static inline void press(button_t b, uint32_t held) { app_on_press(&app, b, held | b, now, &fx); }

static inline cJSON* parse(const fx_t* r) { return cJSON_Parse(r->body); }

static inline const char* behavior(const fx_t* r) {
  static char out[16];
  cJSON* root = cJSON_Parse(r->body);
  cJSON* b = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(root, "hookSpecificOutput"), "decision"), "behavior");
  snprintf(out, sizeof(out), "%s", cJSON_IsString(b) ? b->valuestring : "");
  cJSON_Delete(root);
  return out;
}

// Golden frames render at t=0 so animations are in a fixed phase.
static inline void render_golden(const char* name) {
  fb_t fb;
  app_render(&app, &fb, 0);
  golden_check(&fb, name);
}

// …or at a chosen time (a game-over box that waits out a guard, say).
static inline void render_golden_at(const char* name, uint32_t at) {
  fb_t fb;
  app_render(&app, &fb, at);
  golden_check(&fb, name);
}

static inline int session_by_id(const char* id) {
  for (int i = 0; i < APP_MAX_SESSIONS; i++)
    if (app.sessions[i].used && !strcmp(app.sessions[i].id, id)) return i;
  return -1;
}

static inline int menu_index(menu_kind_t kind) {
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  for (int i = 0; i < n; i++)
    if (items[i].kind == kind) return i;
  return -1;
}

// PS → move the cursor onto `kind` → ✕.
static inline void open_app(menu_kind_t kind) {
  press(BTN_PS, 0);
  int i = menu_index(kind);
  TEST_ASSERT_TRUE_MESSAGE(i >= 0, "menu item missing");
  app.menu_cursor = i;
  press(BTN_CROSS, 0);
}

// Put the menu cursor on the row of `kind` (for a session row: that session) on the level on screen.
static inline void menu_select(menu_kind_t kind, int session) {
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX), at = -1;
  for (int i = 0; i < n; i++)
    if (items[i].kind == kind && (session < 0 || items[i].session == session)) at = i;
  TEST_ASSERT_TRUE_MESSAGE(at >= 0, "menu row missing");
  app.menu_cursor = at;
}

// PS → the focused session's row → ✕ (its submenu: OPEN · STOP · MODE · WORD).
static inline void open_session_menu(void) {
  press(BTN_PS, 0);
  menu_select(MENU_SESSION, app.focus_session);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_SESSION, app.menu_level);
}

// Stopping Claude: PS → the session → STOP (only while it works) → STOP CLAUDE? screen.
static inline void open_stop(void) {
  open_session_menu();
  menu_select(MENU_SESSION_STOP, -1);
  press(BTN_CROSS, 0);
}
