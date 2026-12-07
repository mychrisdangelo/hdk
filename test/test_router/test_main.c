// HTTP API v1 (core/router.c) + the MCP server (core/mcp.c): auth per link, errors for bad input, the status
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
      {"POST", "/api/v1/reset", ""},      {"POST", "/mcp", "{}"},             {"GET", "/api/v1/wifi", NULL},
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
  static const char* const eps[] = {"/mcp", "/hooks", "/hooks/decide", "/api/v1/health", "/api/v1/state",
                                    "/api/v1/focus", "/api/v1/input", "/api/v1/screen.ppm", "/api/v1/reset",
                                    "claude mcp add --transport http", "No Claude Code sessions yet."};
  for (size_t i = 0; i < sizeof(eps) / sizeof(eps[0]); i++) TEST_ASSERT_NOT_NULL_MESSAGE(strstr(html, eps[i]), eps[i]);
  TEST_ASSERT_NOT_NULL(strstr(html, "http://claude-tidbyt.local/mcp"));  // default address without WiFi info
  app_set_network(&app, "up", "192.168.1.42", "");
  TEST_ASSERT_NOT_NULL(strstr(status_page(), "http://192.168.1.42/mcp"));  // no mDNS name: the IP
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
      {"POST", "/mcp"},         {"POST", "/api/v1/reset"}, {"GET", "/api/v1/screen.ppm"},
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

// ================================================================ MCP server (POST /mcp, JSON-RPC 2.0)

#define RPC(id, method, params) \
  "{\"jsonrpc\":\"2.0\",\"id\":" #id ",\"method\":\"" method "\"" params "}"

static void test_mcp_handshake_lists_both_tools(void) {
  uint32_t id = mcp("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\","
                    "\"capabilities\":{},\"clientInfo\":{\"name\":\"claude-code\",\"version\":\"2\"}}}", "mac-a");
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"protocolVersion\":\"2025-06-18\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"tools\":{}"));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"serverInfo\":{\"name\":\"claude-tidbyt\""));
  id = mcp("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}", "mac-a");
  TEST_ASSERT_EQUAL_INT(202, status_of(id));
  TEST_ASSERT_EQUAL_UINT(0, reply_for(id)->body_len);  // notifications: no body
  id = mcp(RPC(2, "tools/list", ""), "mac-a");
  cJSON* j = cJSON_Parse(body_of(id));
  cJSON* tools = cJSON_GetObjectItem(cJSON_GetObjectItem(j, "result"), "tools");
  TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(tools));
  TEST_ASSERT_EQUAL_STRING("status", cJSON_GetObjectItem(cJSON_GetArrayItem(tools, 0), "name")->valuestring);
  cJSON* sf = cJSON_GetArrayItem(tools, 1);
  TEST_ASSERT_EQUAL_STRING("set_focus", cJSON_GetObjectItem(sf, "name")->valuestring);
  cJSON* req = cJSON_GetObjectItem(cJSON_GetObjectItem(sf, "inputSchema"), "required");
  TEST_ASSERT_EQUAL_STRING("label", cJSON_GetArrayItem(req, 0)->valuestring);
  TEST_ASSERT_EQUAL_INT(2, cJSON_GetObjectItem(j, "id")->valueint);  // id echoed
  cJSON_Delete(j);
}

static void test_mcp_initialize_without_a_version_and_ping(void) {
  uint32_t id = mcp("{\"jsonrpc\":\"2.0\",\"id\":\"abc\",\"method\":\"initialize\"}", "");
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"protocolVersion\":\"2025-06-18\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"id\":\"abc\""));  // string ids echoed as strings
  id = mcp(RPC(9, "ping", ""), "");
  TEST_ASSERT_EQUAL_STRING("{\"jsonrpc\":\"2.0\",\"id\":9,\"result\":{}}", body_of(id));
}

static void test_mcp_errors_are_json_rpc_errors(void) {
  static const struct { const char* body; const char* code; } cases[] = {
      {RPC(5, "nope", ""), "-32601"},
      {"not json", "-32700"},
      {"", "-32700"},
      {"[{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}]", "-32700"},  // batches aren't supported
      {"{\"jsonrpc\":\"2.0\",\"id\":6}", "-32600"},                         // no method
      {RPC(7, "tools/call", ",\"params\":{}"), "-32602"},                   // no tool name
      {RPC(8, "tools/call", ",\"params\":{\"name\":\"rm_rf\"}"), "-32602"},  // unknown tool
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    uint32_t id = mcp(cases[i].body, "mac-a");
    TEST_ASSERT_EQUAL_INT_MESSAGE(200, status_of(id), cases[i].body);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(body_of(id), cases[i].code), cases[i].body);
    TEST_ASSERT_TRUE(is_json(body_of(id)));
    fx_free(&fx);
  }
  uint32_t id = mcp("{\"jsonrpc\":\"2.0\",\"result\":{}}", "mac-a");  // a response from the client: nothing to say
  TEST_ASSERT_EQUAL_INT(202, status_of(id));
}

static void test_mcp_needs_post_and_the_token(void) {
  TEST_ASSERT_EQUAL_INT(405, status_of(request("GET", "/mcp", NULL, NULL)));  // no SSE stream
  snprintf(app.token, sizeof(app.token), "secret");
  uint32_t id = mcp(RPC(6, "tools/list", ""), "mac-a");
  TEST_ASSERT_EQUAL_INT(401, status_of(id));
  // regression: this message quotes the --header to add, and the quotes weren't escaped → invalid JSON
  TEST_ASSERT_TRUE(is_json(body_of(id)));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "X-Tidbyt-Token"));
  TEST_ASSERT_EQUAL_INT(401, status_of(request("GET", "/mcp", NULL, NULL)));  // auth before method
  TEST_ASSERT_EQUAL_INT(200, status_of(send("POST", "/mcp", RPC(6, "tools/list", ""), "mac-a", "secret", false, false)));
}

// A session's PreToolUse for our tool arrives just before the tool call → "this session" is known.
static void pre_tool_set_focus(const char* sid, const char* host) {
  hook("/hooks", "PreToolUse", sid, host, "\"tool_name\":\"mcp__tidbyt__set_focus\",\"tool_input\":{\"label\":\"cli\"}");
}
#define SET_FOCUS(label) RPC(3, "tools/call", ",\"params\":{\"name\":\"set_focus\",\"arguments\":{\"label\":\"" label "\"}}")

static void test_mcp_set_focus_finds_the_calling_session(void) {
  post("/hooks", "pre_tool_use_bash", "mac-b");  // another session on another machine, busy with Bash
  pre_tool_set_focus("sess-mcp-1", "mac-a");
  uint32_t id = mcp(SET_FOCUS("cli"), "mac-a");
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "now shows CLI for proj @ mac-a"));
  TEST_ASSERT_NULL(strstr(body_of(id), "isError"));
  int mine = session_by_id("sess-mcp-1"), other = session_by_id("abc12345-0000-4000-8000-000000000001");
  TEST_ASSERT_EQUAL_STRING("CLI", app.sessions[mine].focus);
  TEST_ASSERT_EQUAL_STRING("", app.sessions[other].focus);  // the other session untouched
  id = mcp(RPC(4, "tools/call", ",\"params\":{\"name\":\"status\",\"arguments\":{}}"), "mac-a");
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "proj @ mac-a"));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "word CLI"));
  id = mcp(SET_FOCUS(""), "mac-a");  // empty clears
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "Cleared"));
  TEST_ASSERT_EQUAL_STRING("", app.sessions[mine].focus);
}

static void test_mcp_set_focus_prefers_the_same_machine(void) {
  pre_tool_set_focus("on-a", "mac-a");
  now += 10;
  pre_tool_set_focus("on-b", "mac-b");  // more recent, but another machine
  mcp(SET_FOCUS("mine"), "mac-a");
  TEST_ASSERT_EQUAL_STRING("MINE", app.sessions[session_by_id("on-a")].focus);
  TEST_ASSERT_EQUAL_STRING("", app.sessions[session_by_id("on-b")].focus);
}

// Regression: the calling-session lookup compared the stored (truncated) host to the full header, so a long
// machine name fell through to "any machine" and could label another computer's session.
static void test_mcp_set_focus_with_a_long_machine_name(void) {
  const char* host = "Christophers-MacBook-Pro-2024";
  pre_tool_set_focus("on-long", host);
  now += 10;
  pre_tool_set_focus("on-b", "mac-b");
  mcp(SET_FOCUS("mine"), host);
  TEST_ASSERT_EQUAL_STRING("MINE", app.sessions[session_by_id("on-long")].focus);
  TEST_ASSERT_EQUAL_STRING("", app.sessions[session_by_id("on-b")].focus);
}

static void test_mcp_set_focus_errors_are_tool_errors(void) {
  uint32_t id = mcp(SET_FOCUS("cli"), "mac-a");  // no hook from the caller: can't tell who's calling
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"isError\":true"));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "Couldn't tell which session"));
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
  id = mcp(RPC(3, "tools/call", ",\"params\":{\"name\":\"set_focus\",\"arguments\":{}}"), "mac-a");
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "label is required"));
  id = mcp(RPC(3, "tools/call", ",\"params\":{\"name\":\"set_focus\",\"arguments\":{\"label\":7}}"), "mac-a");
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"isError\":true"));
  id = mcp(RPC(3, "tools/call", ",\"params\":{\"name\":\"set_focus\"}"), "mac-a");  // no arguments at all
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"isError\":true"));
  // explicit session_id: no hook needed
  id = mcp(RPC(3, "tools/call", ",\"params\":{\"name\":\"set_focus\",\"arguments\":{\"label\":\"x\",\"session_id\":\"given\"}}"), "");
  TEST_ASSERT_NULL(strstr(body_of(id), "isError"));
  TEST_ASSERT_EQUAL_STRING("X", app.sessions[session_by_id("given")].focus);
  TEST_ASSERT_EQUAL_STRING("local", app.sessions[session_by_id("given")].host);
}

static void test_mcp_status_with_no_sessions_and_a_full_house(void) {
  uint32_t id = mcp(RPC(1, "tools/call", ",\"params\":{\"name\":\"status\"}"), "");
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "No Claude Code sessions connected"));
  char sid[16], host[24];
  for (int i = 0; i < APP_MAX_SESSIONS; i++) {  // longest names everywhere: the text must stay bounded + valid
    snprintf(sid, sizeof(sid), "s%02d", i);
    snprintf(host, sizeof(host), "host-%02d-\"quoted\"xxxxxx", i);
    hook("/hooks", "SessionStart", sid, host, "\"cwd\":\"/x/a-very-long-project-name-xx\"");
    app_set_focus(&app, host, sid, "SIXTEEN CHARS!!!", now);
    fx_free(&fx);
  }
  hook("/hooks/decide", "PermissionRequest", "s00", "host-00-\"quoted\"xxxxxx", "\"tool_name\":\"Bash\"");
  id = mcp(RPC(1, "tools/call", ",\"params\":{\"name\":\"status\"}"), "");
  cJSON* j = cJSON_Parse(body_of(id));
  TEST_ASSERT_NOT_NULL(j);
  const char* text = cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(j, "result"), "content"), 0), "text")->valuestring;
  TEST_ASSERT_NOT_NULL(strstr(text, "waiting for a button press"));
  TEST_ASSERT_NOT_NULL(strstr(text, "host-11"));  // every session listed
  cJSON_Delete(j);
}

int main(void) {
  UNITY_BEGIN();
  // auth
  RUN_TEST(test_health_is_public_but_minimal_without_the_token);
  RUN_TEST(test_every_control_endpoint_needs_the_token_on_the_lan);
  RUN_TEST(test_unauthenticated_decision_is_refused_at_once_and_never_shown);
  RUN_TEST(test_usb_tether_is_trusted_without_a_token);
  RUN_TEST(test_dev_sim_without_a_token_is_open);
  // errors
  RUN_TEST(test_malformed_hook_bodies_are_400);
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
  // MCP
  RUN_TEST(test_mcp_handshake_lists_both_tools);
  RUN_TEST(test_mcp_initialize_without_a_version_and_ping);
  RUN_TEST(test_mcp_errors_are_json_rpc_errors);
  RUN_TEST(test_mcp_needs_post_and_the_token);
  RUN_TEST(test_mcp_set_focus_finds_the_calling_session);
  RUN_TEST(test_mcp_set_focus_prefers_the_same_machine);
  RUN_TEST(test_mcp_set_focus_with_a_long_machine_name);
  RUN_TEST(test_mcp_set_focus_errors_are_tool_errors);
  RUN_TEST(test_mcp_status_with_no_sessions_and_a_full_house);
  return UNITY_END();
}
