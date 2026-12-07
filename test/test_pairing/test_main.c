// Controller-approved pairing: a computer asks (POST /api/v1/pair), ✕ on the controller approves, it gets its
// own token; ○ refuses; requests expire; PS → COMPUTERS removes one.
#include "../harness.h"
#include "core/pairing.h"

// ---- Pairing: a computer asks, you approve on the controller, it gets its own token ----
static char pbody[256];
static int saves;
// One HTTP call; returns the status, copies the body to pbody, counts FX_CLIENTS_SAVE, empties fx.
static int pcall(const char* method, const char* path, const char* body, const char* token, bool setup_link) {
  http_req_t r = {.method = method, .path = path, .body = body, .body_len = body ? strlen(body) : 0,
                  .token = token, .setup_link = setup_link, .req_id = next_id++};
  router_handle(&app, &r, now, &fx);
  fx_t* f = reply_for(r.req_id);
  int st = f ? f->status : -1;
  snprintf(pbody, sizeof(pbody), "%.*s", f ? (int)f->body_len : 0, f && f->body ? f->body : "");
  for (int i = 0; i < fx.n; i++) saves += fx.v[i].kind == FX_CLIENTS_SAVE;
  fx_free(&fx);
  return st;
}

static void json_field(const char* key, char* out, size_t n) {  // tiny extractor for "key":"value"
  char pat[32];
  snprintf(pat, sizeof(pat), "\"%s\":\"", key);
  const char* p = strstr(pbody, pat);
  out[0] = 0;
  if (!p) return;
  p += strlen(pat);
  size_t k = 0;
  while (*p && *p != '"' && k + 1 < n) out[k++] = *p++;
  out[k] = 0;
}

// Asks to connect as `name`, approves with ✕, collects the token into tok[33]. Returns the poll status.
static int pair_and_approve(const char* name, char* tok) {
  char body[64], id[24], path[48];
  snprintf(body, sizeof(body), "{\"name\":\"%s\"}", name);
  TEST_ASSERT_EQUAL_INT(202, pcall("POST", "/api/v1/pair", body, NULL, false));
  json_field("pair_id", id, sizeof(id));
  press(BTN_CROSS, 0);
  fx_free(&fx);
  snprintf(path, sizeof(path), "/api/v1/pair/%s", id);
  int st = pcall("GET", path, NULL, NULL, false);
  json_field("token", tok, 33);
  return st;
}

static void test_pairing_approve_gives_this_computer_its_own_token(void) {
  snprintf(app.token, sizeof(app.token), "dev-token");  // like the device on WiFi
  saves = 0;
  TEST_ASSERT_EQUAL_INT(401, pcall("GET", "/api/v1/state", NULL, NULL, false));
  TEST_ASSERT_NOT_NULL(strstr((pcall("GET", "/api/v1/health", NULL, NULL, false), pbody), "\"pair\":1"));

  TEST_ASSERT_EQUAL_INT(202, pcall("POST", "/api/v1/pair", "{\"name\":\"Chriss-MacBook-Air\"}", NULL, false));
  char id[24], code[8], path[48];
  json_field("pair_id", id, sizeof(id));
  json_field("code", code, sizeof(code));
  TEST_ASSERT_EQUAL_INT(16, strlen(id));
  TEST_ASSERT_EQUAL_INT(4, strlen(code));
  TEST_ASSERT_TRUE(pair_waiting(&app));
  render_golden("connect_request");  // on top of whatever was showing
  // one request at a time
  TEST_ASSERT_EQUAL_INT(409, pcall("POST", "/api/v1/pair", "{\"name\":\"other\"}", NULL, false));
  snprintf(path, sizeof(path), "/api/v1/pair/%s", id);
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", path, NULL, NULL, false));
  TEST_ASSERT_NOT_NULL(strstr(pbody, "\"state\":\"waiting\""));
  TEST_ASSERT_EQUAL_INT(404, pcall("GET", "/api/v1/pair/0000000000000000", NULL, NULL, false));  // wrong id

  press(BTN_SQUARE, 0);  // other buttons don't answer it
  TEST_ASSERT_TRUE(pair_waiting(&app));
  press(BTN_CROSS, 0);  // ✕ YES
  fx_free(&fx);
  TEST_ASSERT_FALSE(pair_waiting(&app));
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", path, NULL, NULL, false));
  TEST_ASSERT_NOT_NULL(strstr(pbody, "\"state\":\"approved\""));
  char tok[40];
  json_field("token", tok, sizeof(tok));
  TEST_ASSERT_EQUAL_INT(32, strlen(tok));
  TEST_ASSERT_EQUAL_INT(1, saves);  // persisted
  TEST_ASSERT_EQUAL_INT(1, pair_client_count(&app));
  TEST_ASSERT_EQUAL_STRING("Chriss-MacBook-Air", app.clients[0].name);
  TEST_ASSERT_EQUAL_INT(404, pcall("GET", path, NULL, NULL, false));  // the token is handed over once

  TEST_ASSERT_EQUAL_INT(200, pcall("GET", "/api/v1/state", NULL, tok, false));  // its own token works
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", "/api/v1/state", NULL, "dev-token", false));  // dev token still works
  tok[0] = tok[0] == 'a' ? 'b' : 'a';
  TEST_ASSERT_EQUAL_INT(401, pcall("GET", "/api/v1/state", NULL, tok, false));

  // the status page lists the computer by name, never a token
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", "/", NULL, NULL, false));
  TEST_ASSERT_NULL(strstr(pbody, app.clients[0].token));
}

static void test_pairing_no_cooldown_and_expiry(void) {
  snprintf(app.token, sizeof(app.token), "dev-token");
  char id[24], path[48];
  TEST_ASSERT_EQUAL_INT(202, pcall("POST", "/api/v1/pair", "{\"name\":\"stranger\"}", NULL, false));
  json_field("pair_id", id, sizeof(id));
  snprintf(path, sizeof(path), "/api/v1/pair/%s", id);
  press(BTN_CIRCLE, 0);  // ○ NO
  fx_free(&fx);
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", path, NULL, NULL, false));
  TEST_ASSERT_NOT_NULL(strstr(pbody, "\"state\":\"denied\""));
  TEST_ASSERT_NULL(strstr(pbody, "token"));
  TEST_ASSERT_EQUAL_INT(0, pair_client_count(&app));
  TEST_ASSERT_EQUAL_INT(429, pcall("POST", "/api/v1/pair", "{\"name\":\"stranger\"}", NULL, false));  // cooling down
  now += APP_PAIR_COOLDOWN_MS + 1;
  TEST_ASSERT_EQUAL_INT(202, pcall("POST", "/api/v1/pair", "{\"name\":\"<b>x</b>\"}", NULL, false));
  TEST_ASSERT_EQUAL_STRING("bxb", app.pair.name);  // only safe characters kept
  json_field("pair_id", id, sizeof(id));
  snprintf(path, sizeof(path), "/api/v1/pair/%s", id);
  now += APP_PAIR_TTL_MS + 1;  // nobody pressed anything
  app_on_tick(&app, now, &fx);
  fx_free(&fx);
  TEST_ASSERT_FALSE(pair_waiting(&app));
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", path, NULL, NULL, false));
  TEST_ASSERT_NOT_NULL(strstr(pbody, "\"state\":\"expired\""));
  // never from the Tidbyt's setup network
  TEST_ASSERT_TRUE(pcall("POST", "/api/v1/pair", "{\"name\":\"x\"}", NULL, true) != 202);
}

static void test_pairing_computers_app_removes_a_computer(void) {
  snprintf(app.token, sizeof(app.token), "dev-token");
  char a[40], b[40];
  TEST_ASSERT_EQUAL_INT(200, pair_and_approve("mac-a", a));
  TEST_ASSERT_EQUAL_INT(200, pair_and_approve("mac-b", b));
  press(BTN_PS, 0);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX), at = -1;
  for (int i = 0; i < n; i++)
    if (items[i].kind == MENU_APP_COMPUTERS) at = i;
  TEST_ASSERT_TRUE(at >= 0);
  render_golden("menu_with_computers");
  while (app.menu_cursor != at) press(BTN_DOWN, 0);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_COMPUTERS, app.view);
  render_golden("computers_list");
  saves = 0;
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_TRUE(app.computers_armed);
  press(BTN_DOWN, 0);  // any other button cancels
  TEST_ASSERT_FALSE(app.computers_armed);
  press(BTN_UP, 0);    // back on mac-a
  press(BTN_TRIANGLE, 0);
  press(BTN_TRIANGLE, 0);  // removed
  for (int i = 0; i < fx.n; i++) saves += fx.v[i].kind == FX_CLIENTS_SAVE;
  fx_free(&fx);
  TEST_ASSERT_EQUAL_INT(1, saves);
  TEST_ASSERT_EQUAL_INT(1, pair_client_count(&app));
  TEST_ASSERT_EQUAL_INT(401, pcall("GET", "/api/v1/state", NULL, a, false));  // mac-a's token is dead
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", "/api/v1/state", NULL, b, false));  // mac-b untouched
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
}

static void test_pairing_full_list_replaces_oldest_and_load(void) {
  char t[40], first[40];
  for (int i = 0; i < APP_MAX_CLIENTS + 1; i++) {
    char name[16];
    snprintf(name, sizeof(name), "mac-%d", i);
    TEST_ASSERT_EQUAL_INT(200, pair_and_approve(name, i == 0 ? first : t));
  }
  TEST_ASSERT_EQUAL_INT(APP_MAX_CLIENTS, pair_client_count(&app));
  TEST_ASSERT_EQUAL_INT(-1, pair_client_for_token(&app, first));  // mac-0 (oldest) replaced
  TEST_ASSERT_TRUE(pair_client_for_token(&app, t) >= 0);
  // boot: the shell hands back what NVS had; junk entries are skipped
  client_t saved[APP_MAX_CLIENTS];
  memcpy(saved, app.clients, sizeof(saved));
  saved[1].token[5] = 0;  // corrupt
  app_init(&app, now);
  pair_load(&app, saved, APP_MAX_CLIENTS);
  TEST_ASSERT_EQUAL_INT(APP_MAX_CLIENTS - 1, pair_client_count(&app));
  TEST_ASSERT_TRUE(pair_client_for_token(&app, t) >= 0);
}


int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_pairing_approve_gives_this_computer_its_own_token);
  RUN_TEST(test_pairing_no_cooldown_and_expiry);
  RUN_TEST(test_pairing_computers_app_removes_a_computer);
  RUN_TEST(test_pairing_full_list_replaces_oldest_and_load);
  return UNITY_END();
}
