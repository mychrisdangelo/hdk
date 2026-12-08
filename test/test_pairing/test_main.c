// Controller-approved pairing: a computer asks (POST /api/v1/pair), ✕ on the controller approves, it gets its
// own token; ○ refuses; requests expire; PS → COMPUTERS removes one.
#include "../harness.h"
#include "core/pairing.h"

// ---- Pairing: a computer asks, you approve on the controller, it gets its own token ----
static char pbody[8192];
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

static int count_saves(void) {
  int n = 0;
  for (int i = 0; i < fx.n; i++) n += fx.v[i].kind == FX_CLIENTS_SAVE;
  fx_free(&fx);
  return n;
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

static void test_pairing_computer_name_rules(void) {
  char out[APP_CLIENT_NAME_MAX + 1];
  TEST_ASSERT_TRUE(pair_name_ok("  Desk Mac  ", out, sizeof(out)));
  TEST_ASSERT_EQUAL_STRING("Desk Mac", out);  // trimmed both ends
  TEST_ASSERT_TRUE(pair_name_ok("Safari on Mac", out, sizeof(out)));
  TEST_ASSERT_TRUE(pair_name_ok("12345678901234567890123", out, sizeof(out)));   // 23: the most
  TEST_ASSERT_FALSE(pair_name_ok("123456789012345678901234", out, sizeof(out)));  // 24: refused, not cut
  TEST_ASSERT_FALSE(pair_name_ok("", out, sizeof(out)));
  TEST_ASSERT_FALSE(pair_name_ok("   ", out, sizeof(out)));
  TEST_ASSERT_FALSE(pair_name_ok("tab\there", out, sizeof(out)));     // control characters
  TEST_ASSERT_FALSE(pair_name_ok("caf\xc3\xa9", out, sizeof(out)));    // not ASCII (the LED font)
  TEST_ASSERT_FALSE(pair_name_ok(NULL, out, sizeof(out)));
}

static void test_pairing_page_renames_a_computer(void) {
  snprintf(app.token, sizeof(app.token), "dev-token");
  char a[40], b[40];
  TEST_ASSERT_EQUAL_INT(200, pair_and_approve("Browser MacIntel", a));
  TEST_ASSERT_EQUAL_INT(200, pair_and_approve("Browser MacIntel", b));
  saves = 0;
  // not connected: refused, nothing saved
  TEST_ASSERT_EQUAL_INT(401, pcall("POST", "/api/v1/computers/name", "{\"index\":0,\"name\":\"Desk\"}", NULL, false));
  // the setup network never gets here, even with a key
  TEST_ASSERT_EQUAL_INT(403, pcall("POST", "/api/v1/computers/name", "{\"index\":0,\"name\":\"Desk\"}", a, true));
  TEST_ASSERT_EQUAL_INT(405, pcall("GET", "/api/v1/computers/name", NULL, a, false));
  TEST_ASSERT_EQUAL_INT(400, pcall("POST", "/api/v1/computers/name", "{\"index\":0,\"name\":\"   \"}", a, false));
  TEST_ASSERT_EQUAL_INT(400, pcall("POST", "/api/v1/computers/name", "{\"index\":0}", a, false));
  TEST_ASSERT_EQUAL_INT(400, pcall("POST", "/api/v1/computers/name",
                                   "{\"index\":0,\"name\":\"a name that is far too long for it\"}", a, false));
  TEST_ASSERT_EQUAL_INT(404, pcall("POST", "/api/v1/computers/name", "{\"index\":7,\"name\":\"Desk\"}", a, false));
  TEST_ASSERT_EQUAL_INT(0, saves);
  // the page renames any computer by its place in the list
  TEST_ASSERT_EQUAL_INT(200, pcall("POST", "/api/v1/computers/name", "{\"index\":0,\"name\":\" Safari on Mac \"}", b, false));
  TEST_ASSERT_NOT_NULL(strstr(pbody, "\"name\":\"Safari on Mac\""));
  TEST_ASSERT_EQUAL_INT(1, saves);
  // a computer renames itself
  TEST_ASSERT_EQUAL_INT(200, pcall("POST", "/api/v1/computers/name", "{\"self\":true,\"name\":\"Phone\"}", b, false));
  TEST_ASSERT_EQUAL_INT(2, saves);
  TEST_ASSERT_EQUAL_STRING("Safari on Mac", app.clients[pair_client_for_token(&app, a)].name);
  TEST_ASSERT_EQUAL_STRING("Phone", app.clients[pair_client_for_token(&app, b)].name);
  TEST_ASSERT_EQUAL_INT(404, pcall("POST", "/api/v1/computers/name", "{\"self\":true,\"name\":\"X\"}", "dev-token", false));
  // the same name again: fine, nothing to save
  TEST_ASSERT_EQUAL_INT(200, pcall("POST", "/api/v1/computers/name", "{\"self\":true,\"name\":\"Phone\"}", b, false));
  TEST_ASSERT_EQUAL_INT(2, saves);
  // keys still work after a rename; the page sees the new names, which one is this browser, and what each uses
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", "/api/v1/state", NULL, a, false));
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", "/api/v1/home", NULL, b, false));
  TEST_ASSERT_NOT_NULL(strstr(pbody, "\"computers\":[\"Safari on Mac\",\"Phone\"]"));
  TEST_ASSERT_NOT_NULL(strstr(pbody, "\"name\":\"Phone\",\"seen_s\":0,\"self\":true,\"uses\":[\"page\"]"));
  TEST_ASSERT_NOT_NULL(strstr(pbody, "\"name\":\"Safari on Mac\",\"seen_s\":0,\"self\":false,\"uses\":[\"page\"]"));
  TEST_ASSERT_NULL(strstr(pbody, a));  // keys are never on the page
  TEST_ASSERT_NULL(strstr(pbody, b));
  // without a key: names only (no uses / host)
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", "/api/v1/home", NULL, NULL, false));
  TEST_ASSERT_NULL(strstr(pbody, "\"uses\""));
}

static void test_pairing_renamed_hooks_computer_keeps_its_host(void) {
  char a[40];
  TEST_ASSERT_EQUAL_INT(200, pair_and_approve("Chriss-MacBook-Air", a));
  int slot = pair_client_for_token(&app, a);
  pair_touch(&app, a, "Chriss-MacBook-Air", "/hooks", now);  // its Claude Code hooks: X-Tidbyt-Host
  TEST_ASSERT_EQUAL_UINT8(CLIENT_USED_HOOKS, app.client_used[slot]);
  TEST_ASSERT_EQUAL_STRING("Chriss-MacBook-Air", app.client_host[slot]);
  TEST_ASSERT_TRUE(pair_rename(&app, slot, "Work laptop", &fx));
  TEST_ASSERT_EQUAL_INT(1, count_saves());
  TEST_ASSERT_EQUAL_STRING("Work laptop", app.clients[slot].name);
  TEST_ASSERT_EQUAL_STRING("Chriss-MacBook-Air", app.client_host[slot]);  // forget still finds its parked hooks
  TEST_ASSERT_FALSE(pair_rename(&app, slot, "", &fx));
  TEST_ASSERT_FALSE(pair_rename(&app, 99, "X", &fx));
  TEST_ASSERT_EQUAL_INT(0, count_saves());
  pair_forget(&app, slot, &fx);
  fx_free(&fx);
  TEST_ASSERT_EQUAL_STRING("", app.client_host[slot]);
  TEST_ASSERT_EQUAL_UINT8(0, app.client_used[slot]);
}

static void open_computers(void) {
  press(BTN_PS, 0);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX), at = -1;
  for (int i = 0; i < n; i++)
    if (items[i].kind == MENU_APP_COMPUTERS) at = i;
  TEST_ASSERT_TRUE(at >= 0);
  while (app.menu_cursor != at) press(BTN_DOWN, 0);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_COMPUTERS, app.view);
}

static void type_key(char c) {  // move the keyboard's cursor to c (rows of name_pick.c) and press ✕
  static const char* const ROWS[4] = {"ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ .-\x01", "0123456789"};
  for (int r = 0; r < 4; r++) {
    const char* at = strchr(ROWS[r], c);
    if (!at) continue;
    while (app.name_edit.ky != r) press(BTN_DOWN, 0);
    while (app.name_edit.kx != (int)(at - ROWS[r])) press(BTN_RIGHT, 0);
    press(BTN_CROSS, 0);
    return;
  }
  TEST_FAIL_MESSAGE("no such key");
}

static void test_pairing_computers_app_renames_on_the_tidbyt(void) {
  char a[40], b[40];
  TEST_ASSERT_EQUAL_INT(200, pair_and_approve("Browser MacIntel", a));
  TEST_ASSERT_EQUAL_INT(200, pair_and_approve("mac-b", b));
  pair_touch(&app, a, NULL, "/api/v1/home", now);
  pair_touch(&app, b, "mac-b", "/hooks", now);
  open_computers();
  render_golden("computers_list_browser");  // the selected row says what it is
  press(BTN_DOWN, 0);
  render_golden("computers_list_claude_code");
  press(BTN_UP, 0);
  // □ RENAME: the letter keyboard, starting from the old name in capitals
  press(BTN_SQUARE, 0);
  TEST_ASSERT_EQUAL(VIEW_NAME_KEYS, app.view);
  TEST_ASSERT_TRUE(app.name_edit.computer);
  TEST_ASSERT_EQUAL_STRING("BROWSER MACINTEL", app.name_edit.buf);
  render_golden("computers_rename_keys");
  // ○ cancels: back to COMPUTERS, nothing saved
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_COMPUTERS, app.view);
  TEST_ASSERT_EQUAL_INT(0, count_saves());
  // again: delete it all, type DESK MAC, OPTIONS saves
  press(BTN_SQUARE, 0);
  while (app.name_edit.len) press(BTN_SQUARE, 0);
  for (const char* c = "DESK MAC"; *c; c++) type_key(*c);
  TEST_ASSERT_EQUAL_STRING("DESK MAC", app.name_edit.buf);
  render_golden("computers_rename_typed");
  fx_free(&fx);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL_INT(1, count_saves());
  TEST_ASSERT_EQUAL(VIEW_COMPUTERS, app.view);
  TEST_ASSERT_EQUAL_STRING("DESK MAC", app.clients[pair_client_for_token(&app, a)].name);
  TEST_ASSERT_EQUAL_INT(200, pcall("GET", "/api/v1/state", NULL, a, false));  // its key still works
  // an empty name keeps the old one
  press(BTN_SQUARE, 0);
  while (app.name_edit.len) press(BTN_SQUARE, 0);
  render_golden("computers_rename_empty");
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL_INT(0, count_saves());
  TEST_ASSERT_EQUAL_STRING("DESK MAC", app.clients[pair_client_for_token(&app, a)].name);
  // up to 23 letters (longer than a session's 16)
  press(BTN_SQUARE, 0);
  for (int i = 0; i < 30; i++) type_key('A');
  TEST_ASSERT_EQUAL_INT(APP_CLIENT_NAME_MAX, app.name_edit.len);
  // removed meanwhile (the page): nothing saved, back to COMPUTERS
  int slot = pair_client_for_token(&app, a);
  pair_forget(&app, slot, &fx);
  fx_free(&fx);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL_INT(0, count_saves());
  TEST_ASSERT_EQUAL(VIEW_COMPUTERS, app.view);
  TEST_ASSERT_EQUAL_INT(1, pair_client_count(&app));
}


int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_pairing_approve_gives_this_computer_its_own_token);
  RUN_TEST(test_pairing_no_cooldown_and_expiry);
  RUN_TEST(test_pairing_computers_app_removes_a_computer);
  RUN_TEST(test_pairing_full_list_replaces_oldest_and_load);
  RUN_TEST(test_pairing_computer_name_rules);
  RUN_TEST(test_pairing_page_renames_a_computer);
  RUN_TEST(test_pairing_renamed_hooks_computer_keeps_its_host);
  RUN_TEST(test_pairing_computers_app_renames_on_the_tidbyt);
  return UNITY_END();
}
