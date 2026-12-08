// HTTP API v1 (core/router.c): auth per link, errors for bad input, the status
// page, WiFi setup endpoints. Transport-agnostic: the same router runs behind the sim, USB tether and WiFi.
#include "../harness.h"

// ================================================================ auth: token, trusted USB, setup network

static void test_health_is_public_but_minimal_without_the_token(void) {
  snprintf(app.token, sizeof(app.token), "s3cret");
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt.local");
  snprintf(app.health_extra, sizeof(app.health_extra), "{\"heap\":1234}");
  uint32_t h = request("GET", "/api/v1/health", NULL, NULL);
  TEST_ASSERT_EQUAL_INT(200, status_of(h));
  TEST_ASSERT_NOT_NULL(strstr(body_of(h), "\"authed\":false"));
  TEST_ASSERT_NULL(strstr(body_of(h), "sessions"));      // nothing about your sessions
  TEST_ASSERT_NULL(strstr(body_of(h), "192.168.1.42"));  // nor the network
  TEST_ASSERT_NULL(strstr(body_of(h), "heap"));          // nor the device
  uint32_t h2 = request("GET", "/api/v1/health", NULL, "s3cret");
  cJSON* j = cJSON_Parse(body_of(h2));  // the full one is valid JSON with the shell's extras
  TEST_ASSERT_NOT_NULL(j);
  TEST_ASSERT_EQUAL_STRING("192.168.1.42", cJSON_GetObjectItem(j, "ip")->valuestring);
  TEST_ASSERT_EQUAL_INT(0, cJSON_GetObjectItem(j, "sessions")->valueint);
  TEST_ASSERT_EQUAL_INT(1234, cJSON_GetObjectItem(cJSON_GetObjectItem(j, "device"), "heap")->valueint);
  cJSON_Delete(j);
}

// Over WiFi (untrusted) a token gates everything but a minimal health; the USB tether is trusted.
static void test_every_control_endpoint_needs_the_token_on_the_lan(void) {
  snprintf(app.token, sizeof(app.token), "s3cret");
  static const char* const eps[][3] = {
      {"POST", "/hooks", "{}"},           {"POST", "/hooks/decide", "{}"},    {"POST", "/api/v1/input", "{\"button\":\"cross\"}"},
      {"POST", "/api/v1/focus", "{}"},    {"GET", "/api/v1/state", NULL},     {"GET", "/api/v1/screen.ppm", NULL},
      {"POST", "/api/v1/reset", ""},      {"GET", "/api/v1/wifi", NULL},
  };
  static const char* const bad[] = {NULL, "", "S3CRET", "s3cre", "s3cretX"};  // missing, empty, case, prefix, longer
  for (size_t e = 0; e < sizeof(eps) / sizeof(eps[0]); e++)
    for (size_t t = 0; t < sizeof(bad) / sizeof(bad[0]); t++) {
      uint32_t id = request(eps[e][0], eps[e][1], eps[e][2], bad[t]);
      TEST_ASSERT_EQUAL_INT_MESSAGE(401, status_of(id), eps[e][1]);
      TEST_ASSERT_TRUE_MESSAGE(is_json(body_of(id)), eps[e][1]);  // error bodies are JSON too
      fx_free(&fx);
    }
  TEST_ASSERT_EQUAL_INT(200, status_of(request("GET", "/api/v1/state", NULL, "s3cret")));
}

static void test_unauthenticated_decision_is_refused_at_once_and_never_shown(void) {
  snprintf(app.token, sizeof(app.token), "s3cret");
  size_t n;
  char* body = fixture("permission_request_bash", &n);
  http_req_t r = {.method = "POST", .path = "/hooks/decide", .body = body, .body_len = n, .host = "evil", .req_id = next_id++};
  router_handle(&app, &r, now, &fx);
  free(body);
  TEST_ASSERT_EQUAL_INT(401, status_of(r.req_id));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

static void test_usb_tether_is_trusted_without_a_token(void) {
  snprintf(app.token, sizeof(app.token), "s3cret");
  TEST_ASSERT_EQUAL_INT(200, status_of(request_trusted("GET", "/api/v1/state", NULL)));
  TEST_ASSERT_NOT_NULL(strstr(body_of(request_trusted("GET", "/api/v1/health", NULL)), "\"authed\":true"));
  TEST_ASSERT_EQUAL_INT(200, status_of(request_trusted("POST", "/api/v1/input", "{\"button\":\"ps\"}")));
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
}

static void test_dev_sim_without_a_token_is_open(void) {
  TEST_ASSERT_EQUAL_INT(200, status_of(request("GET", "/api/v1/state", NULL, NULL)));
  TEST_ASSERT_NOT_NULL(strstr(body_of(request("GET", "/api/v1/health", NULL, NULL)), "\"auth\":false"));
}

// ================================================================ errors: bad input never crashes or parks

// cJSON recurses per [ / { level; on the shell task's 10 KB stack ~45 levels overflowed (found by the sim's
// device-sized core stack). Deeper than JSON_MAX_DEPTH is refused before parsing, on every endpoint that parses.
static void test_deeply_nested_bodies_are_refused_before_parsing(void) {
  static char deep[2 * 400 + 64];
  char* p = deep + sprintf(deep, "{\"hook_event_name\":\"Stop\",\"session_id\":\"s\",\"x\":");
  for (int i = 0; i < 300; i++) *p++ = '[';
  for (int i = 0; i < 300; i++) *p++ = ']';
  strcpy(p, "}");
  TEST_ASSERT_EQUAL_INT(400, status_of(post_json("/hooks", deep, "mac-a")));
  TEST_ASSERT_EQUAL_INT(400, status_of(post_json("/hooks/decide", deep, "mac-a")));
  TEST_ASSERT_EQUAL_INT(400, status_of(request_trusted("POST", "/api/v1/input", deep)));
  TEST_ASSERT_EQUAL_INT(400, status_of(request_trusted("POST", "/api/v1/focus", deep)));
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
  // within the limit it's an ordinary hook
  TEST_ASSERT_EQUAL_INT(200, status_of(post_json("/hooks", "{\"hook_event_name\":\"Stop\",\"session_id\":\"s\","
                                                 "\"x\":[[[[[[[[[[]]]]]]]]]]}", "mac-a")));
  TEST_ASSERT_EQUAL_INT(1, app_session_count(&app));
}

static void test_malformed_hook_bodies_are_400(void) {
  static const char* const bodies[] = {
      "garbage", "", "[]", "\"str\"", "{}", "{\"hook_event_name\":42,\"session_id\":\"s\"}",
      "{\"hook_event_name\":\"Stop\"}",                        // no session_id
      "{\"hook_event_name\":\"Stop\",\"session_id\":\"\"}",    // empty session_id
      "{\"hook_event_name\":\"Stop\",\"session_id\":7}",       // wrong type
      "{\"hook_event_name\":\"PermissionRequest\",\"session_id\":\"s\"",  // truncated
  };
  for (size_t i = 0; i < sizeof(bodies) / sizeof(bodies[0]); i++) {
    uint32_t a = post_json("/hooks", bodies[i], "mac-a");
    uint32_t b = post_json("/hooks/decide", bodies[i], "mac-a");
    TEST_ASSERT_EQUAL_INT_MESSAGE(400, status_of(a), bodies[i]);
    TEST_ASSERT_EQUAL_INT_MESSAGE(400, status_of(b), bodies[i]);
    TEST_ASSERT_TRUE(is_json(body_of(a)));  // still a JSON error body
    fx_free(&fx);
  }
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
}

// Router bodies are length-delimited, not NUL-terminated: bytes past body_len are never read.
static void test_hook_body_is_read_only_up_to_its_length(void) {
  const char* buf = "{\"hook_event_name\":\"Stop\",\"session_id\":\"s1\"}GARBAGE";
  http_req_t r = {.method = "POST", .path = "/hooks", .body = buf, .body_len = strlen(buf) - 7, .host = "mac-a",
                  .req_id = next_id++};
  router_handle(&app, &r, now, &fx);
  TEST_ASSERT_EQUAL_INT(200, status_of(r.req_id));
  r.body_len = 20;  // cut mid-object
  r.req_id = next_id++;
  router_handle(&app, &r, now, &fx);
  TEST_ASSERT_EQUAL_INT(400, status_of(r.req_id));
}

static void test_unknown_paths_and_methods_are_404(void) {
  TEST_ASSERT_EQUAL_INT(404, status_of(request("GET", "/nope", NULL, NULL)));
  TEST_ASSERT_EQUAL_INT(404, status_of(request("GET", "/hooks", NULL, NULL)));  // hooks are POST only
  TEST_ASSERT_EQUAL_INT(404, status_of(request("PUT", "/hooks", "{}", NULL)));
  TEST_ASSERT_EQUAL_INT(404, status_of(request("DELETE", "/api/v1/state", NULL, NULL)));
  TEST_ASSERT_EQUAL_INT(404, status_of(request("POST", "/api/v1/state", "{}", NULL)));
  TEST_ASSERT_EQUAL_INT(404, status_of(request("GET", "/api/v1/reset", NULL, NULL)));  // reset is POST only
  TEST_ASSERT_EQUAL_INT(404, status_of(request("GET", "/hooks/decide/extra", NULL, NULL)));
}

static void test_input_rejects_unknown_buttons_and_ignores_bad_holds(void) {
  static const char* const bad[] = {"{\"button\":\"banana\"}", "{\"button\":\"\"}", "{\"button\":3}", "{}", "nope", ""};
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    TEST_ASSERT_EQUAL_INT_MESSAGE(400, status_of(request("POST", "/api/v1/input", bad[i], NULL)), bad[i]);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  // hold that isn't a list / unknown names in it: ignored, the press itself still works (plain allow)
  TEST_ASSERT_EQUAL_INT(200, status_of(request("POST", "/api/v1/input", "{\"button\":\"cross\",\"hold\":\"r2\"}", NULL)));
  TEST_ASSERT_NULL(strstr(body_of(id), "updatedPermissions"));
  id = post("/hooks/decide", "permission_request_bash", "mac-a");
  request("POST", "/api/v1/input", "{\"button\":\"cross\",\"hold\":[\"banana\",7,null]}", NULL);
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
  TEST_ASSERT_NULL(strstr(body_of(id), "updatedPermissions"));
  TEST_ASSERT_EQUAL_INT(0, app.held);  // injected presses are momentary
}

static void test_every_button_name_maps_to_its_bit(void) {
  static const struct { const char* name; uint32_t bit; } names[] = {
      {"up", BTN_UP},     {"down", BTN_DOWN},     {"left", BTN_LEFT},         {"right", BTN_RIGHT},   {"cross", BTN_CROSS},
      {"circle", BTN_CIRCLE}, {"square", BTN_SQUARE}, {"triangle", BTN_TRIANGLE}, {"l1", BTN_L1}, {"r1", BTN_R1},
      {"l2", BTN_L2},     {"r2", BTN_R2},         {"l3", BTN_L3},             {"r3", BTN_R3},         {"create", BTN_CREATE},
      {"options", BTN_OPTIONS}, {"ps", BTN_PS},   {"mute", BTN_MUTE},
  };
  for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(names[i].bit, router_button_from_name(names[i].name), names[i].name);
  TEST_ASSERT_EQUAL_HEX32(0, router_button_from_name("CROSS"));  // case-sensitive
  TEST_ASSERT_EQUAL_HEX32(0, router_button_from_name(NULL));
}

static void test_focus_endpoint_validates_its_input(void) {
  static const char* const bad[] = {
      "{\"label\":\"x\"}", "{\"session_id\":\"\",\"label\":\"x\"}", "{\"session_id\":\"s\"}",
      "{\"session_id\":\"s\",\"label\":5}", "{\"session_id\":5,\"label\":\"x\"}", "not json", "",
  };
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    TEST_ASSERT_EQUAL_INT_MESSAGE(400, status_of(post_json("/api/v1/focus", bad[i], "mac-z")), bad[i]);
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
  uint32_t id = post_json("/api/v1/focus", "{\"session_id\":\"s\",\"label\":\"<b>\\\"hi\\\"\"}", "mac-z");
  cJSON* j = cJSON_Parse(body_of(id));  // reply stays valid JSON whatever the label
  TEST_ASSERT_NOT_NULL(j);
  TEST_ASSERT_EQUAL_STRING("<B>\"HI\"", cJSON_GetObjectItem(j, "focus")->valuestring);
  cJSON_Delete(j);
}

// ================================================================ state, screen

static void test_state_and_screen_endpoints(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  cJSON* st = cJSON_Parse(body_of(request("GET", "/api/v1/state", NULL, NULL)));
  TEST_ASSERT_EQUAL_STRING("prompt", cJSON_GetObjectItem(st, "view")->valuestring);
  cJSON* p = cJSON_GetArrayItem(cJSON_GetObjectItem(st, "pending"), 0);
  TEST_ASSERT_EQUAL_STRING("permission", cJSON_GetObjectItem(p, "kind")->valuestring);
  TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(p, "focused")));
  cJSON_Delete(st);
  uint32_t i = request("POST", "/api/v1/input", "{\"button\":\"cross\",\"hold\":[\"r2\"]}", NULL);
  TEST_ASSERT_EQUAL_INT(200, status_of(i));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "updatedPermissions"));  // R2 chord via API
  uint32_t s = request("GET", "/api/v1/screen.ppm", NULL, NULL);
  TEST_ASSERT_EQUAL_STRING("image/x-portable-pixmap", reply_for(s)->content_type);
  TEST_ASSERT_EQUAL_MEMORY("P6\n64 32\n255\n", reply_for(s)->body, 13);
  TEST_ASSERT_EQUAL_UINT(13 + FB_BYTES, reply_for(s)->body_len);
}

static void test_state_json_survives_hostile_strings(void) {
  hook("/hooks", "UserPromptSubmit", "s\\\"1", "\"><script>", "\"prompt\":\"line1\\nline2 \\u0000 \\\"quoted\\\"\"");
  cJSON* st = cJSON_Parse(body_of(request("GET", "/api/v1/state", NULL, NULL)));
  TEST_ASSERT_NOT_NULL(st);
  cJSON* s = cJSON_GetArrayItem(cJSON_GetObjectItem(st, "sessions"), 0);
  TEST_ASSERT_EQUAL_STRING("\"><script>", cJSON_GetObjectItem(s, "host")->valuestring);
  TEST_ASSERT_EQUAL_STRING("s\"1", cJSON_GetObjectItem(s, "session_id")->valuestring);
  TEST_ASSERT_NULL(strchr(cJSON_GetObjectItem(s, "detail")->valuestring, '\n'));  // one line for the screen
  cJSON_Delete(st);
}

// ================================================================ status page (GET /status, no token)

static const char* status_page(void) {
  uint32_t id = send("GET", "/status", NULL, NULL, NULL, false, false);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_EQUAL_STRING("text/html; charset=utf-8", reply_for(id)->content_type);
  return body_of(id);
}

static void test_status_page_is_open_and_shallow(void) {
  post("/hooks", "pre_tool_use_bash", "mac-a");
  app_set_focus(&app, "mac-a", app.sessions[0].id, "tests", now);
  snprintf(app.token, sizeof(app.token), "secret");  // like the device on WiFi: the page needs no token
  const char* html = status_page();
  TEST_ASSERT_NOT_NULL(strstr(html, "TESTS"));
  TEST_ASSERT_NOT_NULL(strstr(html, "mac-a"));
  TEST_ASSERT_NULL(strstr(html, app.sessions[0].detail));  // no commands / prompt text
  TEST_ASSERT_NULL(strstr(html, app.sessions[0].id));      // no session ids
  TEST_ASSERT_NULL(strstr(html, "secret"));                // never the token
  TEST_ASSERT_EQUAL_INT(200, status_of(send("GET", "/status", NULL, NULL, NULL, false, false)));
}

static void test_status_page_lists_every_endpoint(void) {
  const char* html = status_page();
  static const char* const eps[] = {"/hooks", "/hooks/decide", "/api/v1/health", "/api/v1/state",
                                    "/api/v1/name", "/api/v1/names", "/api/v1/input", "/api/v1/screen.ppm", "/api/v1/reset",
                                    "/api/v1/pair", "No Claude Code sessions yet."};
  for (size_t i = 0; i < sizeof(eps) / sizeof(eps[0]); i++) TEST_ASSERT_NOT_NULL_MESSAGE(strstr(html, eps[i]), eps[i]);
  TEST_ASSERT_NULL(strstr(html, "/mcp"));  // no MCP server any more
}

// Project, host, focus word and WiFi name come from the network: the page must escape them.
static void test_status_page_escapes_hostile_names(void) {
  hook("/hooks", "UserPromptSubmit", "s1", "<b>x</b>&\"'", "\"cwd\":\"/x/<svg onload=alert(1)>\",\"prompt\":\"hi\"");
  int si = session_by_id("s1");
  TEST_ASSERT_TRUE(si >= 0);
  app_set_focus(&app, "", "s1", "\"><b>&", now);
  app_set_setup(&app, "", "", "", "<i>net</i>", "", "");
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt.local");
  const char* html = status_page();
  TEST_ASSERT_NULL(strstr(html, "<svg"));
  TEST_ASSERT_NULL(strstr(html, "<b>x"));
  TEST_ASSERT_NULL(strstr(html, "\"><B>"));
  TEST_ASSERT_NULL(strstr(html, "<i>net"));
  TEST_ASSERT_NOT_NULL(strstr(html, "&lt;svg onload=alert(1)&gt;"));
  TEST_ASSERT_NOT_NULL(strstr(html, "&lt;b&gt;x&lt;/b&gt;&amp;&quot;&#39;"));
  TEST_ASSERT_NOT_NULL(strstr(html, "&quot;&gt;&lt;B&gt;&amp;"));
  TEST_ASSERT_NOT_NULL(strstr(html, "&lt;i&gt;net&lt;/i&gt;"));
}

static void test_status_page_with_a_full_house_is_complete(void) {
  char sid[16], host[24];
  for (int i = 0; i < APP_MAX_SESSIONS; i++) {
    snprintf(sid, sizeof(sid), "s%02d", i);
    snprintf(host, sizeof(host), "machine-%02d-&&&&&&&&", i);  // escaping makes it grow
    hook("/hooks", "SessionStart", sid, host, NULL);
    app_set_focus(&app, host, sid, "&&&&&&&&&&&&&&&&", now);
    fx_free(&fx);
  }
  const char* html = status_page();
  TEST_ASSERT_NOT_NULL(strstr(html, "</html>"));  // the buffer grew; nothing truncated
  TEST_ASSERT_NOT_NULL(strstr(html, "machine-11"));
}

// ================================================================ WiFi setup (§4c)

static fx_t* find_wifi_fx(wifi_op_t op) {
  for (int i = 0; i < fx.n; i++)
    if (fx.v[i].kind == FX_WIFI && fx.v[i].wifi_op == op) return &fx.v[i];
  return NULL;
}

static void setup_network_up(void) {
  snprintf(app.token, sizeof(app.token), "secret");  // like the device: token required on the LAN
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "", "", "");
  app_set_network(&app, "setup", "", "claude-tidbyt.local");
}

static void test_wifi_setup_screen_and_join(void) {
  setup_network_up();
  TEST_ASSERT_EQUAL(VIEW_SETUP, app.view);  // no WiFi saved → the setup screen comes up by itself
  render_golden("setup_screen");
  const char* ssids[] = {"HomeNet", "Cafe"};
  int8_t rssi[] = {-48, -77};
  bool secure[] = {true, false};
  app_set_scan(&app, 2, ssids, rssi, secure);
  // the page and its API answer on the setup network, without a token
  uint32_t id = req_link("GET", "/", NULL, true, false);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "Claude Tidbyt"));
  id = req_link("GET", "/api/v1/wifi", NULL, true, false);
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"HomeNet\""));
  TEST_ASSERT_NULL(strstr(body_of(id), "48271936"));  // never echoes passwords
  // join: the password goes to the effect only
  id = req_link("POST", "/api/v1/wifi", "{\"ssid\":\"HomeNet\",\"password\":\"correct horse\"}", true, false);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  fx_t* j = find_wifi_fx(WIFI_JOIN);
  TEST_ASSERT_NOT_NULL(j);
  TEST_ASSERT_EQUAL_STRING("HomeNet", j->ssid);
  TEST_ASSERT_EQUAL_STRING("correct horse", j->body);
  TEST_ASSERT_EQUAL_STRING("joining", app.join_state);
  TEST_ASSERT_NULL(memmem(&app, sizeof(app), "correct horse", 13));  // not kept anywhere in app state
  render_golden("setup_joining");
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "", "failed", "HomeNet");
  render_golden("setup_failed");
  // success: the shell reports the new network; setup closes → home shows the address
  app_set_setup(&app, "", "", "", "HomeNet", "ok", "HomeNet");
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt.local");
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

static void test_setup_network_reaches_only_wifi_setup(void) {
  setup_network_up();
  static const char* const eps[][2] = {
      {"GET", "/api/v1/state"}, {"POST", "/hooks"},        {"POST", "/hooks/decide"}, {"POST", "/api/v1/input"},
      {"POST", "/api/v1/reset"}, {"GET", "/api/v1/screen.ppm"},
      {"GET", "/status"},  // regression: the LAN status page (sessions, hosts) answered on the setup network
  };
  for (size_t i = 0; i < sizeof(eps) / sizeof(eps[0]); i++) {
    uint32_t id = req_link(eps[i][0], eps[i][1], "{}", true, false);
    TEST_ASSERT_EQUAL_INT_MESSAGE(403, status_of(id), eps[i][1]);
    TEST_ASSERT_TRUE(is_json(body_of(id)));
  }
  uint32_t h = req_link("GET", "/api/v1/health", NULL, true, false);  // "are you there?" only
  TEST_ASSERT_NOT_NULL(strstr(body_of(h), "\"authed\":false"));
  h = req_link("GET", "/api/v1/health", NULL, true, true);  // even if it also looked trusted
  TEST_ASSERT_NOT_NULL(strstr(body_of(h), "\"authed\":false"));
}

static void test_wifi_cannot_be_changed_from_the_lan(void) {
  setup_network_up();
  uint32_t id = send("POST", "/api/v1/wifi", "{\"ssid\":\"Evil\",\"password\":\"12345678\"}", NULL, "secret", false, false);
  TEST_ASSERT_EQUAL_INT(403, status_of(id));  // even with the token
  TEST_ASSERT_NULL(find_wifi_fx(WIFI_JOIN));
  TEST_ASSERT_EQUAL_INT(403, status_of(send("GET", "/setup", NULL, NULL, "secret", false, false)));
  TEST_ASSERT_EQUAL_INT(401, status_of(req_link("GET", "/api/v1/wifi", NULL, false, false)));  // status: token
  TEST_ASSERT_EQUAL_INT(200, status_of(send("GET", "/api/v1/wifi", NULL, NULL, "secret", false, false)));
  // over the USB cable (trusted): allowed, that's how tb.py wifi works
  id = req_link("POST", "/api/v1/wifi", "{\"ssid\":\"HomeNet\",\"password\":\"correct horse\"}", false, true);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(find_wifi_fx(WIFI_JOIN));
}

static void test_wifi_join_validates_ssid_and_password(void) {
  setup_network_up();
  static const char* const bad[] = {
      "{\"ssid\":\"HomeNet\",\"password\":\"short\"}",                         // < 8
      "{\"ssid\":\"HomeNet\",\"password\":\"0123456789012345678901234567890123456789012345678901234567890123\"}",  // 64
      "{\"ssid\":\"\",\"password\":\"correct horse\"}",
      "{\"ssid\":\"012345678901234567890123456789012\",\"password\":\"correct horse\"}",  // 33
      "{\"password\":\"correct horse\"}",
      "{\"ssid\":7,\"password\":\"correct horse\"}",
      "{\"ssid\":\"HomeNet\",\"password\":12345678}",  // regression: a non-string password joined as "open network"
      "not json", "",
  };
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    TEST_ASSERT_EQUAL_INT_MESSAGE(400, status_of(req_link("POST", "/api/v1/wifi", bad[i], true, false)), bad[i]);
  TEST_ASSERT_NULL(find_wifi_fx(WIFI_JOIN));
  // limits are inclusive: 32-char SSID, 63-char password; no password = open network
  uint32_t id = req_link("POST", "/api/v1/wifi",
                         "{\"ssid\":\"01234567890123456789012345678901\",\"password\":"
                         "\"012345678901234567890123456789012345678901234567890123456789012\"}", true, false);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  fx_free(&fx);
  id = req_link("POST", "/api/v1/wifi", "{\"ssid\":\"Cafe\"}", true, false);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_EQUAL_STRING("", find_wifi_fx(WIFI_JOIN)->body);
}

static void test_circle_on_the_setup_screen_closes_setup(void) {
  setup_network_up();
  press(BTN_CIRCLE, 0);  // ○ closes the app: setup network off (it's only up while the app is open)
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_NOT_NULL(find_wifi_fx(WIFI_SETUP_OFF));
  fx_free(&fx);
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "HomeNet", "", "");
  app_wifi_setup(&app, true, &fx);
  press(BTN_CIRCLE, 0);  // WiFi saved: ○ cancels setup
  TEST_ASSERT_NOT_NULL(find_wifi_fx(WIFI_SETUP_OFF));
  fx_free(&fx);
  app_wifi_setup(&app, true, &fx);
  req_link("POST", "/api/v1/wifi", "{\"ssid\":\"HomeNet\",\"password\":\"correct horse\"}", true, false);
  fx_free(&fx);
  press(BTN_CIRCLE, 0);  // mid-join: leave the screen, but don't pull the network out from under the join
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_NULL(find_wifi_fx(WIFI_SETUP_OFF));
}

static void test_display_colour_order_is_a_saved_setting(void) {
  uint32_t id = request_trusted("GET", "/api/v1/display", NULL);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"order\":\"rgb\""));
  fx_free(&fx);
  id = request_trusted("POST", "/api/v1/display", "{\"order\":\"brg\"}");
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"order\":\"brg\""));
  TEST_ASSERT_EQUAL_STRING("brg", DISPLAY_ORDERS[app.display_order]);
  int saved = 0;
  for (int i = 0; i < fx.n; i++) saved += fx.v[i].kind == FX_DISPLAY && !strcmp(DISPLAY_ORDERS[fx.v[i].display_order], "brg");
  TEST_ASSERT_EQUAL_INT(1, saved);
  TEST_ASSERT_EQUAL_INT(400, status_of(request_trusted("POST", "/api/v1/display", "{\"order\":\"rgbx\"}")));
  TEST_ASSERT_EQUAL_INT(400, status_of(request_trusted("POST", "/api/v1/display", "{\"swap_gb\":true}")));
  snprintf(app.token, sizeof(app.token), "s3cret");  // on WiFi it needs the token like every control endpoint
  TEST_ASSERT_EQUAL_INT(401, status_of(send("POST", "/api/v1/display", "{\"order\":\"rgb\"}", NULL, NULL, false, false)));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_display_colour_order_is_a_saved_setting);
  // auth
  RUN_TEST(test_health_is_public_but_minimal_without_the_token);
  RUN_TEST(test_every_control_endpoint_needs_the_token_on_the_lan);
  RUN_TEST(test_unauthenticated_decision_is_refused_at_once_and_never_shown);
  RUN_TEST(test_usb_tether_is_trusted_without_a_token);
  RUN_TEST(test_dev_sim_without_a_token_is_open);
  // errors
  RUN_TEST(test_malformed_hook_bodies_are_400);
  RUN_TEST(test_deeply_nested_bodies_are_refused_before_parsing);
  RUN_TEST(test_hook_body_is_read_only_up_to_its_length);
  RUN_TEST(test_unknown_paths_and_methods_are_404);
  RUN_TEST(test_input_rejects_unknown_buttons_and_ignores_bad_holds);
  RUN_TEST(test_every_button_name_maps_to_its_bit);
  RUN_TEST(test_focus_endpoint_validates_its_input);
  // state, screen
  RUN_TEST(test_state_and_screen_endpoints);
  RUN_TEST(test_state_json_survives_hostile_strings);
  // status page
  RUN_TEST(test_status_page_is_open_and_shallow);
  RUN_TEST(test_status_page_lists_every_endpoint);
  RUN_TEST(test_status_page_escapes_hostile_names);
  RUN_TEST(test_status_page_with_a_full_house_is_complete);
  // WiFi setup
  RUN_TEST(test_wifi_setup_screen_and_join);
  RUN_TEST(test_setup_network_reaches_only_wifi_setup);
  RUN_TEST(test_wifi_cannot_be_changed_from_the_lan);
  RUN_TEST(test_wifi_join_validates_ssid_and_password);
  RUN_TEST(test_circle_on_the_setup_screen_closes_setup);
  return UNITY_END();
}
