// Browser pages + their endpoints (core/web.c): the page, the public summary, YES/NO from the browser,
// removing a computer, the connect helpers.
#include "../harness.h"
#include "core/pairing.h"
#include "core/web_assets.h"

static void test_pages_are_one_static_file_open_to_the_lan(void) {
  const char* paths[] = {"/", "/claude", "/admin"};
  for (int i = 0; i < 3; i++) {
    uint32_t id = send("GET", paths[i], NULL, NULL, NULL, false, false);
    TEST_ASSERT_EQUAL_INT(200, status_of(id));
    TEST_ASSERT_EQUAL_STRING(WEB_INDEX_HTML, body_of(id));
  }
  TEST_ASSERT_NOT_NULL(strstr(WEB_INDEX_HTML, "Connect this browser"));
  TEST_ASSERT_NOT_NULL(strstr(WEB_INDEX_HTML, "Add a computer"));
  // never on the setup network
  TEST_ASSERT_TRUE(status_of(send("GET", "/", NULL, NULL, NULL, false, true)) != 200 ||
                   strcmp(body_of(send("GET", "/", NULL, NULL, NULL, false, true)), WEB_INDEX_HTML));
}

static void test_home_summary_is_shallow(void) {
  post("/hooks", "pre_tool_use_bash", "mac-a");
  post("/hooks/decide", "permission_request_bash", "mac-a");
  snprintf(app.token, sizeof(app.token), "dev");  // from here on, like the device on WiFi
  uint32_t id = send("GET", "/api/v1/home", NULL, NULL, NULL, false, false);  // no token needed
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  const char* b = body_of(id);
  TEST_ASSERT_TRUE(is_json(b));
  TEST_ASSERT_NOT_NULL(strstr(b, "\"host\":\"mac-a\""));
  TEST_ASSERT_NOT_NULL(strstr(b, "\"waiting\":1"));
  TEST_ASSERT_NULL(strstr(b, "rm -rf"));        // no commands
  TEST_ASSERT_NULL(strstr(b, "session_id"));    // no ids
  TEST_ASSERT_NULL(strstr(b, "\"dev\""));       // no token
}

static void test_tidbyt_name_is_set_from_the_page_and_tells_units_apart(void) {
  app_set_unit(&app, "2374");
  snprintf(app.token, sizeof(app.token), "dev");
  TEST_ASSERT_EQUAL_INT(401, status_of(request("POST", "/api/v1/tidbyt_name", "{\"tidbyt_name\":\"DESK\"}", NULL)));
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_TIDBYT_NAME));
  TEST_ASSERT_EQUAL_INT(400, status_of(request("POST", "/api/v1/tidbyt_name", "{\"tidbyt_name\":\"<b>x</b>\"}", "dev")));
  TEST_ASSERT_EQUAL_INT(400, status_of(request("POST", "/api/v1/tidbyt_name", "{}", "dev")));
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_TIDBYT_NAME));
  uint32_t id = request("POST", "/api/v1/tidbyt_name", "{\"tidbyt_name\":\"desk\"}", "dev");
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"tidbyt_name\":\"DESK\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"label\":\"DESK (TIDBYT 2374)\""));
  TEST_ASSERT_EQUAL_STRING("DESK", last_fx(FX_TIDBYT_NAME)->tidbyt_name);  // the shell saves it
  // everyone who can reach it sees the Tidbyt name and build: health (no token), the page summary
  id = request("GET", "/api/v1/health", NULL, NULL);
  TEST_ASSERT_TRUE(is_json(body_of(id)));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"tidbyt_name\":\"DESK\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"commit\":"));
  id = request("GET", "/api/v1/health", NULL, "dev");
  TEST_ASSERT_TRUE(is_json(body_of(id)));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"tidbyt_name\":\"DESK\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"built\":"));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"display_order\":\"rgb\""));
  id = request("GET", "/api/v1/home", NULL, NULL);
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"tidbyt_name\":\"DESK\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"commit\":"));
  id = request("POST", "/api/v1/tidbyt_name", "{\"tidbyt_name\":\"\"}", "dev");  // "" removes it
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_EQUAL_STRING("", last_fx(FX_TIDBYT_NAME)->tidbyt_name);
  TEST_ASSERT_EQUAL_STRING("", app.tidbyt_name);
}

static void test_browser_answers_yes_and_no(void) {
  uint32_t hook = post("/hooks/decide", "permission_request_bash", "mac-a");  // hooks before the token
  snprintf(app.token, sizeof(app.token), "dev");
  uint32_t seq = app.pending[app.focus_pending].seq;
  char body[64];
  snprintf(body, sizeof(body), "{\"seq\":%u,\"allow\":true}", (unsigned)seq);
  TEST_ASSERT_EQUAL_INT(401, status_of(send("POST", "/api/v1/answer", body, NULL, NULL, false, false)));
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_REPLY) - 1);  // the hook is still parked
  uint32_t id = send("POST", "/api/v1/answer", body, NULL, "dev", false, false);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(strstr(body_of(hook), "\"allow\""));  // Claude got its answer
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  TEST_ASSERT_EQUAL_INT(409, status_of(send("POST", "/api/v1/answer", body, NULL, "dev", false, false)));  // only once
  fx_free(&fx);
  app.token[0] = 0;
  hook = post("/hooks/decide", "permission_request_bash", "mac-a");
  snprintf(app.token, sizeof(app.token), "dev");
  seq = app.pending[app.focus_pending].seq;
  snprintf(body, sizeof(body), "{\"seq\":%u,\"allow\":false}", (unsigned)seq);
  TEST_ASSERT_EQUAL_INT(200, status_of(send("POST", "/api/v1/answer", body, NULL, "dev", false, false)));
  TEST_ASSERT_NOT_NULL(strstr(body_of(hook), "\"deny\""));
  TEST_ASSERT_EQUAL_INT(400, status_of(send("POST", "/api/v1/answer", "{\"seq\":1}", NULL, "dev", false, false)));
}

static void test_questions_stay_on_the_controller(void) {
  post("/hooks/decide", "pre_tool_use_ask", "mac-a");
  snprintf(app.token, sizeof(app.token), "dev");
  TEST_ASSERT_EQUAL_INT(1, app_pending_count(&app));
  char body[64];
  snprintf(body, sizeof(body), "{\"seq\":%u,\"allow\":true}", (unsigned)app.pending[app.focus_pending].seq);
  TEST_ASSERT_EQUAL_INT(409, status_of(send("POST", "/api/v1/answer", body, NULL, "dev", false, false)));
  TEST_ASSERT_EQUAL_INT(1, app_pending_count(&app));
}

static void test_admin_removes_a_computer(void) {
  snprintf(app.token, sizeof(app.token), "dev");
  client_t c[2] = {{.used = true, .name = "mac-a", .token = "0123456789abcdef0123456789abcdef", .seq = 1},
                   {.used = true, .name = "mac-b", .token = "fedcba9876543210fedcba9876543210", .seq = 2}};
  pair_load(&app, c, 2);
  TEST_ASSERT_EQUAL_INT(401, status_of(send("POST", "/api/v1/computers/forget", "{\"index\":0}", NULL, NULL, false, false)));
  TEST_ASSERT_EQUAL_INT(404, status_of(send("POST", "/api/v1/computers/forget", "{\"index\":5}", NULL, "dev", false, false)));
  TEST_ASSERT_EQUAL_INT(200, status_of(send("POST", "/api/v1/computers/forget", "{\"index\":0}", NULL, "dev", false, false)));
  TEST_ASSERT_EQUAL_INT(1, pair_client_count(&app));
  TEST_ASSERT_EQUAL_INT(1, count_fx(FX_CLIENTS_SAVE));
  TEST_ASSERT_EQUAL_INT(401, status_of(send("GET", "/api/v1/state", NULL, NULL, "0123456789abcdef0123456789abcdef", false, false)));
}

// ---------------------------------------------------------------- the Controller section: pairing from the page

static bool search_is(bool on) {
  for (int i = fx.n - 1; i >= 0; i--)
    if (fx.v[i].kind == FX_BT_PAIR) return fx.v[i].rumble_ms == (on ? 1 : 0);
  return false;
}

static cJSON* home_controller(cJSON** root) {
  uint32_t id = send("GET", "/api/v1/home", NULL, NULL, NULL, false, false);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  *root = cJSON_Parse(body_of(id));
  TEST_ASSERT_NOT_NULL(*root);
  return cJSON_GetObjectItem(*root, "controller");
}

static const char* pairing_state(void) {
  static char st[16];
  cJSON* root;
  cJSON* c = home_controller(&root);
  snprintf(st, sizeof(st), "%s", cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(c, "pairing"), "state")));
  cJSON_Delete(root);
  return st;
}

static void connect_pad(const char* name) {
  pad_state_t st = {.connected = true, .battery = 127, .kind = PAD_KIND_JOYCON};
  app_set_pad(&app, &st, name, 60);
}

static void test_page_pairs_a_controller_and_the_search_closes_when_one_connects(void) {
  snprintf(app.token, sizeof(app.token), "dev");
  TEST_ASSERT_EQUAL_INT(401, status_of(send("POST", "/api/v1/controller/pair", "{}", NULL, NULL, false, false)));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_EQUAL_STRING("idle", pairing_state());
  TEST_ASSERT_EQUAL_INT(405, status_of(send("GET", "/api/v1/controller/pair", NULL, NULL, "dev", false, false)));
  uint32_t id = send("POST", "/api/v1/controller/pair", "{}", NULL, "dev", false, false);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"state\":\"searching\""));
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);  // the Tidbyt shows the pairing screen (the how-to) too
  TEST_ASSERT_TRUE(search_is(true));
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_BT_FORGET));
  fb_t f;
  app_render(&app, &f, now + 1);  // at its own time: SEARCHING 3:00 (it gives up by itself), the first how-to page
  golden_check(&f, "pair_from_page");
  now += 1000;
  app_set_pad_link(&app, 12, "Joy-Con (R)");  // seen, not connected yet
  cJSON* root;
  cJSON* c = home_controller(&root);
  cJSON* pr = cJSON_GetObjectItem(c, "pairing");
  TEST_ASSERT_EQUAL_STRING("searching", cJSON_GetStringValue(cJSON_GetObjectItem(pr, "state")));
  TEST_ASSERT_EQUAL_STRING("Joy-Con (R)", cJSON_GetStringValue(cJSON_GetObjectItem(pr, "found")));
  TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(pr, "from_page")));
  TEST_ASSERT_EQUAL_INT(179, cJSON_GetObjectItem(pr, "left_s")->valueint);
  cJSON* how = cJSON_GetObjectItem(pr, "how_to");  // the pairing screen's own text; the last kind used first
  TEST_ASSERT_EQUAL_INT(3, cJSON_GetArraySize(how));
  TEST_ASSERT_EQUAL_STRING("dualsense", cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(how, 0), "kind")));
  TEST_ASSERT_NOT_NULL(strstr(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(how, 1), "text")), "SYNC"));
  cJSON_Delete(root);
  now += 500;
  connect_pad("Joy-Con (R)");
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);  // "ON: Joy-Con (R)" for a moment
  TEST_ASSERT_EQUAL_STRING("connected", pairing_state());
  now += APP_PAIR_WEB_CLOSE_MS;
  fx_free(&fx);
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);  // closed by itself: the radio is free again
  TEST_ASSERT_TRUE(search_is(false));
  TEST_ASSERT_EQUAL_STRING("PAIRED: JOY-CON (R)", app.hint);
  c = home_controller(&root);
  pr = cJSON_GetObjectItem(c, "pairing");
  TEST_ASSERT_EQUAL_STRING("connected", cJSON_GetStringValue(cJSON_GetObjectItem(pr, "state")));
  TEST_ASSERT_EQUAL_STRING("Joy-Con (R)", cJSON_GetStringValue(cJSON_GetObjectItem(pr, "connected_name")));
  TEST_ASSERT_EQUAL_STRING("joycon", cJSON_GetStringValue(cJSON_GetObjectItem(c, "kind")));
  TEST_ASSERT_EQUAL_INT(60, cJSON_GetObjectItem(c, "hz")->valueint);
  TEST_ASSERT_EQUAL_INT(12, cJSON_GetObjectItem(c, "gap_ms")->valueint);
  TEST_ASSERT_EQUAL_INT(50, cJSON_GetObjectItem(c, "battery_pct")->valueint);
  TEST_ASSERT_EQUAL_STRING("joycon",  // the Joy-Con's instructions now come first
      cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(pr, "how_to"), 0), "kind")));
  cJSON_Delete(root);
}

static void test_page_pairing_gives_up_after_three_minutes(void) {
  snprintf(app.token, sizeof(app.token), "dev");
  TEST_ASSERT_EQUAL_INT(200, status_of(send("POST", "/api/v1/controller/pair", "{}", NULL, "dev", false, false)));
  now += APP_PAIR_WEB_MS - 1;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  now += 1;
  fx_free(&fx);
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_TRUE(search_is(false));
  TEST_ASSERT_EQUAL_STRING("timed_out", pairing_state());
  TEST_ASSERT_EQUAL_STRING("PAIRING TIMED OUT", app.hint);
}

static void test_pairing_opened_on_the_tidbyt_never_times_out(void) {  // someone is there; ○ closes it
  open_app(MENU_APP_PAIR);
  now += 10 * APP_PAIR_WEB_MS;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  TEST_ASSERT_EQUAL_STRING("searching", pairing_state());
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL_STRING("closed", pairing_state());
}

static void test_page_stops_the_search(void) {
  snprintf(app.token, sizeof(app.token), "dev");
  TEST_ASSERT_EQUAL_INT(409, status_of(send("POST", "/api/v1/controller/stop", "{}", NULL, "dev", false, false)));
  TEST_ASSERT_EQUAL_INT(200, status_of(send("POST", "/api/v1/controller/pair", "{}", NULL, "dev", false, false)));
  TEST_ASSERT_EQUAL_INT(401, status_of(send("POST", "/api/v1/controller/stop", "{}", NULL, NULL, false, false)));
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  fx_free(&fx);
  TEST_ASSERT_EQUAL_INT(200, status_of(send("POST", "/api/v1/controller/stop", "{}", NULL, "dev", false, false)));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_TRUE(search_is(false));
  TEST_ASSERT_EQUAL_STRING("stopped", pairing_state());
}

static void test_page_forgets_controllers_once_then_pairs(void) {
  connect_pad("Joy-Con (R)");
  uint32_t id = request_trusted("POST", "/api/v1/controller/pair", "{\"forget\":true}");  // the USB cable is trusted
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_EQUAL_INT(1, count_fx(FX_BT_FORGET));
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  now += 2000;  // a double click / a retry: refused, nothing forgotten twice
  TEST_ASSERT_EQUAL_INT(429, status_of(request_trusted("POST", "/api/v1/controller/pair", "{\"forget\":true}")));
  TEST_ASSERT_EQUAL_INT(1, count_fx(FX_BT_FORGET));
  TEST_ASSERT_EQUAL_INT(200, status_of(request_trusted("POST", "/api/v1/controller/pair", "{}")));  // plain pair: fine
  // the same controller paired again after the forget counts as connected (it dropped when its keys went)
  pad_state_t gone = {.connected = false, .battery = PAD_BATTERY_UNKNOWN, .kind = PAD_KIND_JOYCON};
  app_set_pad(&app, &gone, "", 0);
  app_on_tick(&app, now, &fx);
  connect_pad("Joy-Con (R)");
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL_STRING("connected", pairing_state());
  now += APP_PAIR_FORGET_GUARD_MS;
  TEST_ASSERT_EQUAL_INT(200, status_of(request_trusted("POST", "/api/v1/controller/pair", "{\"forget\":true}")));
  TEST_ASSERT_EQUAL_INT(2, count_fx(FX_BT_FORGET));
}

static void test_page_pairing_refused_during_wifi_setup_and_on_the_setup_network(void) {
  snprintf(app.token, sizeof(app.token), "dev");
  TEST_ASSERT_EQUAL_INT(403, status_of(send("POST", "/api/v1/controller/pair", "{}", NULL, NULL, false, true)));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  app_set_network(&app, "setup", "", "");
  TEST_ASSERT_EQUAL_INT(409, status_of(send("POST", "/api/v1/controller/pair", "{}", NULL, "dev", false, false)));
  TEST_ASSERT_TRUE(app.view != VIEW_PAIR);
}

static void test_page_pairing_pauses_a_game_like_the_menu_does(void) {
  snprintf(app.token, sizeof(app.token), "dev");
  open_app(MENU_APP_SNAKE);
  TEST_ASSERT_EQUAL_INT(200, status_of(send("POST", "/api/v1/controller/pair", "{}", NULL, "dev", false, false)));
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  TEST_ASSERT_EQUAL_INT(200, status_of(send("POST", "/api/v1/controller/pair", "{}", NULL, "dev", false, false)));  // again: restarts
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  TEST_ASSERT_TRUE(search_is(true));
}

static void test_a_computer_removes_itself_with_its_own_token(void) {
  snprintf(app.token, sizeof(app.token), "dev");
  client_t c[2] = {{.used = true, .name = "mac-a", .token = "0123456789abcdef0123456789abcdef", .seq = 1},
                   {.used = true, .name = "mac-b", .token = "fedcba9876543210fedcba9876543210", .seq = 2}};
  pair_load(&app, c, 2);
  const char* self = "{\"self\":true}";
  TEST_ASSERT_EQUAL_INT(401, status_of(send("POST", "/api/v1/computers/forget", self, NULL, NULL, false, false)));
  TEST_ASSERT_EQUAL_INT(404, status_of(send("POST", "/api/v1/computers/forget", self, NULL, "dev", false, false)));  // not a computer
  TEST_ASSERT_EQUAL_INT(200, status_of(send("POST", "/api/v1/computers/forget", self, NULL, "fedcba9876543210fedcba9876543210", false, false)));
  TEST_ASSERT_EQUAL_INT(1, pair_client_count(&app));
  TEST_ASSERT_EQUAL_STRING("mac-a", app.clients[0].used ? app.clients[0].name : app.clients[1].name);  // only itself
}

static void test_connect_md_names_this_tidbyt(void) {
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt.local");
  const char* md = body_of(send("GET", "/connect.md", NULL, NULL, NULL, false, false));
  TEST_ASSERT_NULL(strstr(md, "TIDBYT/"));  // every placeholder filled in
  TEST_ASSERT_NOT_NULL(strstr(md, "http://claude-tidbyt.local/connect.py"));
  TEST_ASSERT_EQUAL_STRING(WEB_CONNECT_PY, body_of(send("GET", "/connect.py", NULL, NULL, NULL, false, false)));
}

static cJSON* home_via(bool trusted) {
  fx_free(&fx);
  uint32_t id = send("GET", "/api/v1/home", NULL, NULL, NULL, trusted, false);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  return cJSON_Parse(body_of(id));
}
static const char* jstr(cJSON* o, const char* a, const char* b) {
  cJSON* v = cJSON_GetObjectItem(o, a);
  if (b) v = cJSON_GetObjectItem(v, b);
  return cJSON_IsString(v) ? v->valuestring : "(missing)";
}

static void test_home_says_which_tidbyt_how_it_is_reached_and_over_which_link(void) {
  cJSON* h = home_via(false);  // plain simulator: no WiFi in this build
  TEST_ASSERT_EQUAL_STRING("none", jstr(h, "mode", "id"));
  TEST_ASSERT_EQUAL_STRING("network", jstr(h, "via", NULL));
  TEST_ASSERT_EQUAL_STRING("TIDBYT", jstr(h, "unit", "name"));
  cJSON_Delete(h);
  app_set_unit(&app, "2374");
  app_set_setup(&app, "", "", "", "HomeNet", "", "");
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt-2374.local");
  app_set_net_alias(&app, "claude-tidbyt.local", false);
  h = home_via(false);
  TEST_ASSERT_EQUAL_STRING("wifi", jstr(h, "mode", "id"));
  TEST_ASSERT_EQUAL_STRING("WiFi", jstr(h, "mode", "title"));
  TEST_ASSERT_NOT_NULL(strstr(jstr(h, "mode", "detail"), "open to computers on this network"));
  TEST_ASSERT_EQUAL_STRING("TIDBYT 2374", jstr(h, "unit", "name"));
  TEST_ASSERT_EQUAL_STRING("claude-tidbyt-2374.local", jstr(h, "unit", "host"));
  TEST_ASSERT_EQUAL_STRING("claude-tidbyt.local", jstr(h, "unit", "alias"));
  TEST_ASSERT_EQUAL_STRING("http://claude-tidbyt-2374.local", jstr(h, "url", NULL));  // its own name, never the shared one
  cJSON_Delete(h);
  app_set_wifi_enabled(&app, false);
  app_set_network(&app, "off", "", "");
  app_set_net_alias(&app, "", false);
  h = home_via(true);  // over the USB bridge
  TEST_ASSERT_EQUAL_STRING("usb", jstr(h, "mode", "id"));
  TEST_ASSERT_EQUAL_STRING("usb", jstr(h, "via", NULL));
  TEST_ASSERT_EQUAL_STRING("", jstr(h, "url", NULL));  // other computers can't reach it
  TEST_ASSERT_NOT_NULL(strstr(jstr(h, "mode", "detail"), "WiFi is off"));
  TEST_ASSERT_FALSE(cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(h, "wifi"), "on")));
  cJSON_Delete(h);
}

static void test_health_names_the_unit_with_and_without_a_token(void) {
  app_set_unit(&app, "2374");
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt-2374.local");
  snprintf(app.token, sizeof(app.token), "dev");
  const char* b = body_of(send("GET", "/api/v1/health", NULL, NULL, NULL, false, false));
  TEST_ASSERT_TRUE(is_json(b));
  TEST_ASSERT_NOT_NULL(strstr(b, "\"unit\":\"TIDBYT 2374\""));
  TEST_ASSERT_NULL(strstr(b, "\"mode\""));  // minimal: nothing else
  b = body_of(send("GET", "/api/v1/health", NULL, NULL, "dev", false, false));
  TEST_ASSERT_TRUE(is_json(b));
  TEST_ASSERT_NOT_NULL(strstr(b, "\"unit\":\"TIDBYT 2374\""));
  TEST_ASSERT_NOT_NULL(strstr(b, "\"mode\":\"wifi\""));
  TEST_ASSERT_NOT_NULL(strstr(b, "\"mdns\":\"claude-tidbyt-2374.local\""));
  TEST_ASSERT_NOT_NULL(strstr(b, "\"wifi_on\":true"));
}

static void test_home_reports_when_each_computer_was_last_seen(void) {
  snprintf(app.token, sizeof(app.token), "dev");
  client_t c[2] = {{.used = true, .name = "mac-a", .token = "0123456789abcdef0123456789abcdef", .seq = 1},
                   {.used = true, .name = "mac-b", .token = "fedcba9876543210fedcba9876543210", .seq = 2}};
  pair_load(&app, c, 2);
  send("GET", "/api/v1/state", NULL, NULL, "0123456789abcdef0123456789abcdef", false, false);
  now += 5000;
  cJSON* h = home_via(false);
  cJSON* seen = cJSON_GetObjectItem(h, "computers_seen_s");
  TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(seen));
  TEST_ASSERT_EQUAL_INT(5, cJSON_GetArrayItem(seen, 0)->valueint);
  TEST_ASSERT_EQUAL_INT(-1, cJSON_GetArrayItem(seen, 1)->valueint);  // not since boot
  cJSON_Delete(h);
  send("GET", "/api/v1/state", NULL, NULL, "wrong-token-0123456789abcdef0123", false, false);  // refused: no touch
  TEST_ASSERT_EQUAL_UINT32(0, app.client_seen[1]);
}

static void test_page_has_one_flow_to_add_remove_and_check_a_computer(void) {
  static const char* const must[] = {"id=s-computers", "id=s-add", "id=s-remove", "id=s-check", "id=s-you",
                                     "--dry-run", "--remove --yes", "--status", "/connect.py\" target=_blank",
                                     "USB only.", "USB bridge", "Connect this browser", "Add a computer"};
  for (size_t i = 0; i < sizeof(must) / sizeof(must[0]); i++) TEST_ASSERT_NOT_NULL_MESSAGE(strstr(WEB_INDEX_HTML, must[i]), must[i]);
  TEST_ASSERT_NULL(strstr(WEB_INDEX_HTML, "id=n-admin"));  // no tabs any more
  TEST_ASSERT_NOT_NULL(strstr(WEB_CONNECT_PY, "def status("));
  TEST_ASSERT_NOT_NULL(strstr(WEB_CONNECT_PY, "\"--dry-run\""));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_home_says_which_tidbyt_how_it_is_reached_and_over_which_link);
  RUN_TEST(test_health_names_the_unit_with_and_without_a_token);
  RUN_TEST(test_home_reports_when_each_computer_was_last_seen);
  RUN_TEST(test_page_has_one_flow_to_add_remove_and_check_a_computer);
  RUN_TEST(test_pages_are_one_static_file_open_to_the_lan);
  RUN_TEST(test_home_summary_is_shallow);
  RUN_TEST(test_browser_answers_yes_and_no);
  RUN_TEST(test_questions_stay_on_the_controller);
  RUN_TEST(test_admin_removes_a_computer);
  RUN_TEST(test_a_computer_removes_itself_with_its_own_token);
  RUN_TEST(test_connect_md_names_this_tidbyt);
  RUN_TEST(test_tidbyt_name_is_set_from_the_page_and_tells_units_apart);
  RUN_TEST(test_page_pairs_a_controller_and_the_search_closes_when_one_connects);
  RUN_TEST(test_page_pairing_gives_up_after_three_minutes);
  RUN_TEST(test_pairing_opened_on_the_tidbyt_never_times_out);
  RUN_TEST(test_page_stops_the_search);
  RUN_TEST(test_page_forgets_controllers_once_then_pairs);
  RUN_TEST(test_page_pairing_refused_during_wifi_setup_and_on_the_setup_network);
  RUN_TEST(test_page_pairing_pauses_a_game_like_the_menu_does);
  return UNITY_END();
}
