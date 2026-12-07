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

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_pages_are_one_static_file_open_to_the_lan);
  RUN_TEST(test_home_summary_is_shallow);
  RUN_TEST(test_browser_answers_yes_and_no);
  RUN_TEST(test_questions_stay_on_the_controller);
  RUN_TEST(test_admin_removes_a_computer);
  RUN_TEST(test_a_computer_removes_itself_with_its_own_token);
  RUN_TEST(test_connect_md_names_this_tidbyt);
  return UNITY_END();
}
