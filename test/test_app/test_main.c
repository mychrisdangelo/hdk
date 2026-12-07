// Reducer + router behaviour, driven exactly like the shells drive it.
#include <cJSON.h>
#include <string.h>
#include <unity.h>

#include "../fixture.h"
#include "../golden.h"
#include "core/pairing.h"
#include "core/router.h"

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

// POST a fixture; returns req_id. Effects accumulate in fx.
static uint32_t post(const char* path, const char* name, const char* host) {
  size_t n;
  char* body = fixture(name, &n);
  http_req_t r = {.method = "POST", .path = path, .body = body, .body_len = n, .host = host, .req_id = next_id++};
  router_handle(&app, &r, now, &fx);
  free(body);
  return r.req_id;
}

static uint32_t request(const char* method, const char* path, const char* body, const char* token) {
  http_req_t r = {.method = method, .path = path, .body = body, .body_len = body ? strlen(body) : 0,
                  .token = token, .req_id = next_id++};
  router_handle(&app, &r, now, &fx);
  return r.req_id;
}

static fx_t* reply_for(uint32_t id) {
  for (int i = 0; i < fx.n; i++)
    if (fx.v[i].kind == FX_REPLY && fx.v[i].req_id == id) return &fx.v[i];
  return NULL;
}

static void press(button_t b, uint32_t held) { app_on_press(&app, b, held | b, now, &fx); }

static const char* behavior(const fx_t* r) {
  static char out[16];
  cJSON* root = cJSON_Parse(r->body);
  cJSON* b = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(root, "hookSpecificOutput"), "decision"), "behavior");
  snprintf(out, sizeof(out), "%s", cJSON_IsString(b) ? b->valuestring : "");
  cJSON_Delete(root);
  return out;
}

// ---------------------------------------------------------------- status

static void render_golden(const char* name);

static void test_status_flow_replies_immediately(void) {
  uint32_t a = post("/hooks", "session_start", "mac-a");
  TEST_ASSERT_NOT_NULL(reply_for(a));
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(a)->body);
  TEST_ASSERT_EQUAL_INT(1, app_session_count(&app));
  TEST_ASSERT_EQUAL_STRING("hdk", app.sessions[0].project);
  post("/hooks", "user_prompt_submit", "mac-a");
  TEST_ASSERT_EQUAL(SESS_THINKING, app.sessions[0].status);
  post("/hooks", "pre_tool_use_bash", "mac-a");
  TEST_ASSERT_EQUAL(SESS_TOOL, app.sessions[0].status);
  TEST_ASSERT_EQUAL_STRING("Bash", app.sessions[0].tool);
  post("/hooks", "post_tool_use_bash", "mac-a");
  TEST_ASSERT_EQUAL(SESS_THINKING, app.sessions[0].status);
  post("/hooks", "stop", "mac-a");
  TEST_ASSERT_EQUAL(SESS_DONE, app.sessions[0].status);
  TEST_ASSERT_EQUAL_STRING("auto", app.sessions[0].mode);
  TEST_ASSERT_EQUAL_INT(2, app.sessions[0].bg_tasks);
  post("/hooks", "session_end", "mac-a");
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
}

static void test_same_session_id_on_two_machines_is_two_sessions(void) {
  post("/hooks", "session_start", "mac-a");
  post("/hooks", "session_start", "mac-b");
  post("/hooks", "session_start", NULL);  // no header → "local"
  TEST_ASSERT_EQUAL_INT(3, app_session_count(&app));
  int first = app.focus_session;
  press(BTN_R1, 0);
  TEST_ASSERT_NOT_EQUAL(first, app.focus_session);
  press(BTN_R1, 0);
  press(BTN_R1, 0);
  TEST_ASSERT_EQUAL_INT(first, app.focus_session);  // wraps around
}

// ---------------------------------------------------------------- permission

static void test_permission_is_parked_then_allowed_with_cross(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_NULL(reply_for(id));  // parked: no reply yet
  TEST_ASSERT_EQUAL_INT(1, app_pending_count(&app));
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  TEST_ASSERT_EQUAL(SESS_NEEDS_YOU, app.sessions[0].status);
  press(BTN_CROSS, 0);
  fx_t* r = reply_for(id);
  TEST_ASSERT_NOT_NULL(r);
  TEST_ASSERT_EQUAL_STRING("allow", behavior(r));
  TEST_ASSERT_NULL(strstr(r->body, "updatedPermissions"));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

static void test_permission_deny_with_triangle(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_EQUAL_STRING("deny", behavior(reply_for(id)));
}

static void test_permission_always_allow_with_r2_cross(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_CROSS, BTN_R2);
  fx_t* r = reply_for(id);
  TEST_ASSERT_EQUAL_STRING("allow", behavior(r));
  TEST_ASSERT_NOT_NULL(strstr(r->body, "updatedPermissions"));
}

static void test_arrows_move_focus_and_cross_presses_it(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");  // has a suggestion → YES ALWAYS NO
  TEST_ASSERT_EQUAL_INT(3, app_permission_buttons(&app.pending[app.focus_pending]));
  press(BTN_RIGHT, 0);
  press(BTN_RIGHT, 0);  // → NO
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("deny", behavior(reply_for(id)));
  id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_LEFT, 0);   // wraps YES → NO
  press(BTN_LEFT, 0);   // → ALWAYS
  press(BTN_CROSS, 0);
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "updatedPermissions"));
}

static void test_ps_backs_out_and_cross_reopens(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_NULL(reply_for(id));
  press(BTN_CROSS, 0);  // the session (marked !) → its prompt
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  press(BTN_CROSS, 0);  // allow
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
}

static void test_queue_of_prompts_across_machines(void) {
  uint32_t a = post("/hooks/decide", "permission_request_bash", "mac-a");
  uint32_t b = post("/hooks/decide", "permission_request_bash", "mac-b");
  TEST_ASSERT_EQUAL_INT(2, app_pending_count(&app));
  press(BTN_CROSS, 0);  // oldest first (mac-a)
  TEST_ASSERT_NOT_NULL(reply_for(a));
  TEST_ASSERT_NULL(reply_for(b));
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);  // next one opens automatically
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_EQUAL_STRING("deny", behavior(reply_for(b)));
}

static void test_timeout_answers_empty_so_terminal_asks(void) {
  app.decide_timeout_ms = 5000;
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  now += 4999;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_NULL(reply_for(id));
  now += 1;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
}

static void test_client_closed_clears_without_reply(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  app_on_request_closed(&app, id, now, &fx);
  TEST_ASSERT_NULL(reply_for(id));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

static void test_session_end_releases_its_prompts(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  post("/hooks", "session_end", "mac-a");
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);
}

// ---------------------------------------------------------------- AskUserQuestion

static void test_question_picker_two_questions(void) {
  uint32_t status = post("/hooks", "pre_tool_use_ask", "mac-a");  // status copy (matcher "*")
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(status)->body);
  uint32_t id = post("/hooks/decide", "pre_tool_use_ask", "mac-a");
  TEST_ASSERT_NULL(reply_for(id));
  press(BTN_DOWN, 0);   // React -> Vue
  press(BTN_CROSS, 0);  // single-select: choose + advance
  press(BTN_CROSS, 0);  // q2 multi: toggle Tests
  press(BTN_DOWN, 0);
  press(BTN_DOWN, 0);
  press(BTN_CROSS, 0);  // toggle CI
  TEST_ASSERT_NULL(reply_for(id));
  press(BTN_SQUARE, 0);  // send
  fx_t* r = reply_for(id);
  TEST_ASSERT_NOT_NULL(r);
  cJSON* root = cJSON_Parse(r->body);
  cJSON* ans = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(root, "hookSpecificOutput"), "updatedInput"), "answers");
  TEST_ASSERT_EQUAL_STRING("Vue", cJSON_GetObjectItem(ans, "Which framework should the dashboard use?")->valuestring);
  TEST_ASSERT_EQUAL_STRING("Tests, CI", cJSON_GetObjectItem(ans, "Which extras do you want?")->valuestring);
  cJSON_Delete(root);
}

static void test_question_decline_with_triangle(void) {
  uint32_t id = post("/hooks/decide", "pre_tool_use_ask", "mac-a");
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);
}

static void test_decide_endpoint_ignores_non_decisions(void) {
  uint32_t id = post("/hooks/decide", "pre_tool_use_bash", "mac-a");
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
}

static void test_reset_clears_sessions_and_releases_prompts(void) {
  post("/hooks", "session_start", "mac-a");
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-b");
  uint32_t r = request("POST", "/api/v1/reset", "", NULL);
  TEST_ASSERT_EQUAL_INT(200, reply_for(r)->status);
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

static void test_ps_opens_home_menu_with_sessions_and_apps(void) {
  post("/hooks", "session_start", "mac-a");
  post("/hooks", "session_start", "mac-b");
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_INT(6, n);  // 2 sessions + Controller test + Pair + Snake + Computers
  TEST_ASSERT_EQUAL(MENU_APP_CONTROLLER, items[2].kind);
  press(BTN_UP, 0);  // wraps to the last row: Computers
  TEST_ASSERT_EQUAL_INT(5, app.menu_cursor);
  press(BTN_UP, 0);  // Snake
  press(BTN_UP, 0);  // Pair controller
  press(BTN_UP, 0);  // Controller test
  TEST_ASSERT_EQUAL_INT(2, app.menu_cursor);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_DIAG, app.view);
  press(BTN_TRIANGLE, 0);  // buttons are just being tested in diagnostics
  TEST_ASSERT_EQUAL(VIEW_DIAG, app.view);
  press(BTN_CIRCLE, 0);  // ○ too: it's being tested, not "back"
  TEST_ASSERT_EQUAL(VIEW_DIAG, app.view);
  press(BTN_PS, 0);  // only PS leaves
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  app.menu_cursor = 5;  // PS reopens Home at the focused session; put the cursor on the last row (Computers)
  press(BTN_DOWN, 0);  // wrap → first session
  press(BTN_DOWN, 0);  // → second session
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_EQUAL_INT(items[1].session, app.focus_session);
  press(BTN_CIRCLE, 0);  // ○ on a session → menu
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_INT(1, app.menu_cursor);  // remembers where you were
}

static void test_prompt_interrupts_menu_and_controller_test(void) {
  press(BTN_CREATE, 0);
  TEST_ASSERT_EQUAL(VIEW_DIAG, app.view);
  post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  post("/hooks/decide", "permission_request_bash", "mac-b");
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
}

static cJSON* parse(const fx_t* r) { return cJSON_Parse(r->body); }

static void test_circle_while_working_stops_at_next_hook(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  post("/hooks", "pre_tool_use_bash", "mac-a");
  press(BTN_CIRCLE, 0);  // ○ is "back" now: never stops
  TEST_ASSERT_FALSE(app.sessions[0].stop_requested);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  press(BTN_CIRCLE, 0);  // ○ in Home → back to the session
  press(BTN_CROSS, 0);   // ✕ on a working session → STOP CLAUDE?
  TEST_ASSERT_EQUAL(VIEW_STOP, app.view);
  render_golden("claude_stop_confirm");
  press(BTN_CIRCLE, 0);  // ○ backs out, nothing stopped
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_FALSE(app.sessions[0].stop_requested);
  press(BTN_CROSS, 0);
  press(BTN_CROSS, 0);  // confirm
  TEST_ASSERT_TRUE(app.sessions[0].stop_requested);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);  // stays on the session, shows STOPPING
  uint32_t id = post("/hooks", "post_tool_use_bash", "mac-a");
  cJSON* r = parse(reply_for(id));
  TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(r, "continue")));
  TEST_ASSERT_NOT_NULL(cJSON_GetObjectItem(r, "stopReason"));
  cJSON_Delete(r);
  TEST_ASSERT_FALSE(app.sessions[0].stop_requested);
  TEST_ASSERT_EQUAL(SESS_IDLE, app.sessions[0].status);
  TEST_ASSERT_EQUAL(STOP_DONE, app.sessions[0].stop_outcome);
  id = post("/hooks", "pre_tool_use_bash", "mac-a");  // delivered once only
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);
}

static void test_stop_on_pre_tool_use_also_denies_the_tool(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  press(BTN_CROSS, 0);
  press(BTN_CROSS, 0);
  uint32_t id = post("/hooks", "pre_tool_use_bash", "mac-a");
  cJSON* r = parse(reply_for(id));
  TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(r, "continue")));
  TEST_ASSERT_EQUAL_STRING("deny", cJSON_GetObjectItem(cJSON_GetObjectItem(r, "hookSpecificOutput"), "permissionDecision")->valuestring);
  cJSON_Delete(r);
}

static void test_new_prompt_cancels_a_pending_stop(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  press(BTN_CROSS, 0);
  press(BTN_CROSS, 0);
  post("/hooks", "stop", "mac-a");  // turn ended before any tool: a text-only reply
  TEST_ASSERT_FALSE(app.sessions[0].stop_requested);
  TEST_ASSERT_EQUAL(STOP_TOO_LATE, app.sessions[0].stop_outcome);  // tell the user, don't pretend
  fb_t fb;
  app_render(&app, &fb, 5000);
  golden_check(&fb, "claude_finished_first");
  post("/hooks", "user_prompt_submit", "mac-a");
  TEST_ASSERT_EQUAL(STOP_NONE, app.sessions[0].stop_outcome);
  post("/hooks", "stop", "mac-a");
  press(BTN_CIRCLE, 0);  // done → ○ is just "back"
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
}

static void test_circle_on_a_prompt_is_back(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_CIRCLE, 0);  // back: nothing answered, still waiting
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_NULL(reply_for(id));
  TEST_ASSERT_EQUAL_INT(1, app_pending_count(&app));
  uint32_t q = post("/hooks/decide", "pre_tool_use_ask", "mac-b");
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_NULL(reply_for(q));
}

static void test_cross_with_nothing_to_do_shows_a_hint(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  post("/hooks", "stop", "mac-a");  // done
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_TRUE(app.hint[0] && app.hint_until > now);
}

static void test_ps_leaves_prompt_unanswered(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_PS, 0);
  TEST_ASSERT_NULL(reply_for(id));
  TEST_ASSERT_EQUAL_INT(1, app_pending_count(&app));
}

static void test_stop_finishes_normally_unless_waiting(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  uint32_t id = post("/hooks/decide", "stop", "mac-a");  // Stop now goes to /hooks/decide
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);
  TEST_ASSERT_EQUAL(SESS_DONE, app.sessions[0].status);
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
}

static void test_square_waits_and_quick_reply_continues(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  press(BTN_SQUARE, 0);  // wait for me when done
  TEST_ASSERT_TRUE(app.sessions[0].wait_for_me);
  uint32_t id = post("/hooks/decide", "stop", "mac-a");
  TEST_ASSERT_NULL(reply_for(id));  // held
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  TEST_ASSERT_EQUAL(PEND_STOP, app.pending[app.focus_pending].kind);
  press(BTN_DOWN, 0);  // RUN THE TESTS
  press(BTN_CROSS, 0);
  cJSON* r = parse(reply_for(id));
  TEST_ASSERT_EQUAL_STRING("block", cJSON_GetObjectItem(r, "decision")->valuestring);
  TEST_ASSERT_NOT_NULL(strstr(cJSON_GetObjectItem(r, "reason")->valuestring, "Run the tests"));
  cJSON_Delete(r);
  TEST_ASSERT_EQUAL(SESS_THINKING, app.sessions[0].status);
  TEST_ASSERT_TRUE(app.sessions[0].wait_for_me);  // stays on for the next turn
}

static void test_thats_all_and_triangle_let_claude_finish(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  press(BTN_SQUARE, 0);
  uint32_t id = post("/hooks/decide", "stop", "mac-a");
  const quick_reply_t* q;
  int n = app_quick_replies(&q);
  TEST_ASSERT_NULL(q[n - 1].instruction);  // last = THAT'S ALL
  press(BTN_UP, 0);  // wraps to THAT'S ALL
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);
  TEST_ASSERT_EQUAL(SESS_DONE, app.sessions[0].status);
  id = post("/hooks/decide", "stop", "mac-a");
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);
  press(BTN_SQUARE, 0);  // off again
  id = post("/hooks/decide", "stop", "mac-a");
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);
}

static void test_stop_not_held_while_a_prompt_is_open(void) {
  press(BTN_SQUARE, 0);  // no session yet: nothing to toggle, must not crash
  post("/hooks", "user_prompt_submit", "mac-a");
  press(BTN_SQUARE, 0);
  post("/hooks/decide", "permission_request_bash", "mac-a");
  uint32_t id = post("/hooks/decide", "stop", "mac-a");
  TEST_ASSERT_EQUAL_STRING("{}", reply_for(id)->body);  // every path replies
}

static void test_always_on_a_file_write_switches_to_accept_edits(void) {
  uint32_t id = post("/hooks/decide", "permission_request_write", "mac-a");  // real recording (scrubbed)
  TEST_ASSERT_TRUE(app_always_is_accept_edits(&app.pending[app.focus_pending]));
  press(BTN_CROSS, BTN_R2);  // R2+✕ = the EDITS button
  cJSON* r = parse(reply_for(id));
  cJSON* d = cJSON_GetObjectItem(cJSON_GetObjectItem(r, "hookSpecificOutput"), "decision");
  TEST_ASSERT_EQUAL_STRING("allow", cJSON_GetObjectItem(d, "behavior")->valuestring);
  cJSON* up = cJSON_GetArrayItem(cJSON_GetObjectItem(d, "updatedPermissions"), 0);
  TEST_ASSERT_EQUAL_STRING("setMode", cJSON_GetObjectItem(up, "type")->valuestring);
  TEST_ASSERT_EQUAL_STRING("acceptEdits", cJSON_GetObjectItem(up, "mode")->valuestring);
  cJSON_Delete(r);
  id = post("/hooks/decide", "permission_request_bash", "mac-a");  // a Bash rule is still ALWAYS
  TEST_ASSERT_FALSE(app_always_is_accept_edits(&app.pending[app.focus_pending]));
}

static uint32_t post_json(const char* path, const char* body, const char* host) {
  http_req_t r = {.method = "POST", .path = path, .body = body, .body_len = strlen(body), .host = host, .req_id = next_id++};
  router_handle(&app, &r, now, &fx);
  return r.req_id;
}

static void test_focus_word_replaces_spinner_word(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  const char* sid = app.sessions[0].id;
  char body[160];
  snprintf(body, sizeof(body), "{\"session_id\":\"%s\",\"label\":\"  windows port  \"}", sid);
  uint32_t id = post_json("/api/v1/focus", body, "mac-b");  // matched by session id, whatever the host header
  TEST_ASSERT_EQUAL_INT(200, reply_for(id)->status);
  TEST_ASSERT_EQUAL_INT(1, app_session_count(&app));
  TEST_ASSERT_EQUAL_STRING("WINDOWS PORT", app.sessions[0].focus);  // upper-cased, trimmed
  snprintf(body, sizeof(body), "{\"session_id\":\"%s\",\"label\":\"a really long focus label\"}", sid);
  post_json("/api/v1/focus", body, "mac-a");
  TEST_ASSERT_EQUAL_INT(APP_FOCUS_MAX, (int)strlen(app.sessions[0].focus));
  snprintf(body, sizeof(body), "{\"session_id\":\"%s\",\"label\":\"\"}", sid);
  post_json("/api/v1/focus", body, "mac-a");
  TEST_ASSERT_EQUAL_STRING("", app.sessions[0].focus);
}

static void test_focus_creates_unknown_session_and_rejects_bad_input(void) {
  uint32_t id = post_json("/api/v1/focus", "{\"session_id\":\"abc-123\",\"label\":\"cli\"}", "mac-z");
  TEST_ASSERT_EQUAL_INT(200, reply_for(id)->status);
  TEST_ASSERT_EQUAL_STRING("CLI", app.sessions[0].focus);
  TEST_ASSERT_EQUAL_STRING("mac-z", app.sessions[0].host);
  id = post_json("/api/v1/focus", "{\"label\":\"x\"}", "mac-z");
  TEST_ASSERT_EQUAL_INT(400, reply_for(id)->status);
  id = post_json("/api/v1/focus", "not json", "mac-z");
  TEST_ASSERT_EQUAL_INT(400, reply_for(id)->status);
}

static void test_quiet_session_stops_pretending(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  TEST_ASSERT_FALSE(app_session_quiet(&app.sessions[0], now + 60000));
  TEST_ASSERT_TRUE(app_session_quiet(&app.sessions[0], now + APP_QUIET_MS + 1));
  fb_t fb;
  app_render(&app, &fb, now + 5 * 60000);  // 5 minutes of silence
  golden_check(&fb, "claude_home_quiet");
  post("/hooks/decide", "permission_request_bash", "mac-a");  // waiting on you is not "quiet"
  TEST_ASSERT_FALSE(app_session_quiet(&app.sessions[0], now + 10 * 60000));
}

// ---------------------------------------------------------------- router

static void test_snake_plays_eats_and_crashes(void) {
  press(BTN_PS, 0);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX), si = -1;
  for (int i = 0; i < n; i++) if (items[i].kind == MENU_APP_SNAKE) si = i;
  TEST_ASSERT_TRUE(si >= 0);
  app.menu_cursor = si;
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_SNAKE, app.view);
  snake_t* g = &app.snake;
  TEST_ASSERT_EQUAL(SNAKE_READY, g->state);
  render_golden("snake_ready");
  // put food right in front of the head and go
  g->fx = (uint8_t)(g->x[g->head] + 1);
  g->fy = g->y[g->head];
  press(BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, g->state);
  TEST_ASSERT_EQUAL_INT(1, snake_tick(g, now));
  TEST_ASSERT_EQUAL_INT(1, g->score);
  for (int i = 0; i < 3; i++) snake_tick(g, now + 1000u * (i + 1));
  TEST_ASSERT_EQUAL_INT(5, g->len);  // +2 per bite
  render_golden("snake_playing");
  // reversing is ignored; ○ goes back to the menu and pauses
  TEST_ASSERT_FALSE(snake_press(g, BTN_LEFT, now));
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL(SNAKE_PAUSED, g->state);
  // crash into yourself: a tight square turn with len 5
  app.menu_cursor = si;
  press(BTN_CROSS, 0);  // SNAKE again: resumes paused
  TEST_ASSERT_EQUAL(VIEW_SNAKE, app.view);
  press(BTN_CROSS, 0);  // unpause
  uint32_t t = now + 10000;
  snake_press(g, BTN_DOWN, t); snake_tick(g, t += 1000);
  snake_press(g, BTN_LEFT, t); snake_tick(g, t += 1000);
  snake_press(g, BTN_UP, t);
  TEST_ASSERT_EQUAL_INT(-1, snake_tick(g, t += 1000));
  TEST_ASSERT_EQUAL(SNAKE_DEAD, g->state);
  TEST_ASSERT_EQUAL_INT(1, g->best);
  snake_press(g, BTN_CROSS, t + 100);  // too soon after the crash: ignored
  TEST_ASSERT_EQUAL(SNAKE_DEAD, g->state);
  render_golden("snake_crashed");
  snake_press(g, BTN_CROSS, t + 1000);  // restart
  TEST_ASSERT_EQUAL(SNAKE_READY, g->state);
  TEST_ASSERT_EQUAL_INT(0, g->score);
  TEST_ASSERT_EQUAL_INT(1, g->best);
}

static void test_pair_app_searches_only_while_open(void) {
  press(BTN_PS, 0);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  for (int i = 0; i < n; i++) if (items[i].kind == MENU_APP_PAIR) app.menu_cursor = i;
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  bool on = false;
  for (int i = 0; i < fx.n; i++) on |= fx.v[i].kind == FX_BT_PAIR && fx.v[i].rumble_ms == 1;
  TEST_ASSERT_TRUE(on);
  render_golden("pair_searching");
  snprintf(app.pad_name, sizeof(app.pad_name), "Pro Controller");
  render_golden("pair_connected");
  press(BTN_TRIANGLE, 0);  // arm
  TEST_ASSERT_TRUE(app.forget_armed);
  render_golden("pair_forget_confirm");
  press(BTN_DOWN, 0);  // anything else cancels
  TEST_ASSERT_FALSE(app.forget_armed);
  press(BTN_TRIANGLE, 0);
  press(BTN_TRIANGLE, 0);  // confirm
  bool forgot = false;
  for (int i = 0; i < fx.n; i++) forgot |= fx.v[i].kind == FX_BT_FORGET;
  TEST_ASSERT_TRUE(forgot);
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);  // stays: pair the controller again right away
  fx_free(&fx);
  press(BTN_CIRCLE, 0);  // done: search off
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  bool off = false;
  for (int i = 0; i < fx.n; i++) off |= fx.v[i].kind == FX_BT_PAIR && fx.v[i].rumble_ms == 0;
  TEST_ASSERT_TRUE(off);
}

static void test_status_page_is_open_and_shallow(void) {
  post("/hooks", "pre_tool_use_bash", "mac-a");
  app_set_focus(&app, "mac-a", app.sessions[0].id, "tests", now);
  snprintf(app.token, sizeof(app.token), "secret");  // like the device on WiFi: the page needs no token
  http_req_t r = {.method = "GET", .path = "/", .req_id = next_id++};  // LAN, no token
  router_handle(&app, &r, now, &fx);
  const fx_t* f = reply_for(r.req_id);
  TEST_ASSERT_EQUAL_INT(200, f->status);
  TEST_ASSERT_NOT_NULL(strstr(f->body, "TESTS"));
  TEST_ASSERT_NOT_NULL(strstr(f->body, "mac-a"));
  TEST_ASSERT_NULL(strstr(f->body, app.sessions[0].detail));  // no commands / prompt text
  TEST_ASSERT_NULL(strstr(f->body, app.sessions[0].id));      // no session ids
  TEST_ASSERT_NULL(strstr(f->body, "secret"));
}

static uint32_t mcp(const char* body, const char* host) {
  http_req_t r = {.method = "POST", .path = "/mcp", .body = body, .body_len = strlen(body), .host = host,
                  .req_id = next_id++};
  router_handle(&app, &r, now, &fx);
  return r.req_id;
}

static void test_mcp_server_handshake_and_tools(void) {
  uint32_t id = mcp("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\","
                    "\"capabilities\":{},\"clientInfo\":{\"name\":\"claude-code\",\"version\":\"2\"}}}", "mac-a");
  TEST_ASSERT_EQUAL_INT(200, reply_for(id)->status);
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "\"protocolVersion\":\"2025-06-18\""));
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "\"tools\":{}"));
  id = mcp("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}", "mac-a");
  TEST_ASSERT_EQUAL_INT(202, reply_for(id)->status);
  id = mcp("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}", "mac-a");
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "\"name\":\"set_focus\""));
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "\"name\":\"status\""));

  // a session's PreToolUse for our tool arrives just before the tool call → "this session" is known
  post("/hooks", "pre_tool_use_bash", "mac-b");  // another session on another machine, busy with Bash
  const char* pre = "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"sess-mcp-1\",\"cwd\":\"/x/hdk\","
                    "\"tool_name\":\"mcp__tidbyt__set_focus\",\"tool_input\":{\"label\":\"cli\"}}";
  http_req_t h = {.method = "POST", .path = "/hooks", .body = pre, .body_len = strlen(pre), .host = "mac-a", .req_id = next_id++};
  router_handle(&app, &h, now, &fx);
  id = mcp("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"set_focus\",\"arguments\":{\"label\":\"cli\"}}}",
           "mac-a");
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "now shows CLI for hdk @ mac-a"));
  int mine = -1, other = -1;
  for (int i = 0; i < APP_MAX_SESSIONS; i++) {
    if (!app.sessions[i].used) continue;
    if (!strcmp(app.sessions[i].id, "sess-mcp-1")) mine = i;
    else other = i;
  }
  TEST_ASSERT_EQUAL_STRING("CLI", app.sessions[mine].focus);
  TEST_ASSERT_EQUAL_STRING("", app.sessions[other].focus);  // the other session untouched
  id = mcp("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"status\",\"arguments\":{}}}", "mac-a");
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "hdk @ mac-a"));
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "word CLI"));
  id = mcp("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"nope\"}", "mac-a");
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "-32601"));
  id = mcp("not json", "mac-a");
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "-32700"));
  // auth: same token as the rest of the API
  snprintf(app.token, sizeof(app.token), "secret");
  id = mcp("{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"tools/list\"}", "mac-a");
  TEST_ASSERT_EQUAL_INT(401, reply_for(id)->status);
}

static void test_power_on_pairing_window(void) {
  app_boot_window(&app, now, 30000, true);  // never paired: countdown screen
  TEST_ASSERT_EQUAL(VIEW_BOOT, app.view);
  render_golden("boot_pairing");
  app_on_tick(&app, now + 5000, &fx);
  TEST_ASSERT_EQUAL(VIEW_BOOT, app.view);
  TEST_ASSERT_TRUE(app_boot_searching(&app, now + 5000));
  app_on_tick(&app, now + 30001, &fx);  // time up → normal program
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_FALSE(app_boot_searching(&app, now + 30001));
  app_boot_window(&app, now, 30000, true);
  app.pad.connected = true;  // a controller connected → done early
  app_on_tick(&app, now + 100, &fx);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  app.pad.connected = false;
  app_boot_window(&app, now, 30000, false);  // paired before: normal screen, quiet search
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_TRUE(app_boot_searching(&app, now + 1000));
  app_on_tick(&app, now + 30001, &fx);
  TEST_ASSERT_FALSE(app_boot_searching(&app, now + 30001));
}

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

static void test_router_auth_and_errors(void) {
  snprintf(app.token, sizeof(app.token), "s3cret");
  uint32_t h = request("GET", "/api/v1/health", NULL, NULL);
  TEST_ASSERT_EQUAL_INT(200, reply_for(h)->status);  // health is public
  uint32_t a = request("POST", "/hooks", "{}", NULL);
  TEST_ASSERT_EQUAL_INT(401, reply_for(a)->status);
  uint32_t b = request("POST", "/hooks", "garbage", "s3cret");
  TEST_ASSERT_EQUAL_INT(400, reply_for(b)->status);
  uint32_t c = request("GET", "/nope", NULL, "s3cret");
  TEST_ASSERT_EQUAL_INT(404, reply_for(c)->status);
  uint32_t d = request("POST", "/api/v1/input", "{\"button\":\"banana\"}", "s3cret");
  TEST_ASSERT_EQUAL_INT(400, reply_for(d)->status);
}

static void test_router_input_and_state_and_screen(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  uint32_t s = request("GET", "/api/v1/state", NULL, NULL);
  TEST_ASSERT_NOT_NULL(strstr(reply_for(s)->body, "\"kind\":\"permission\""));
  uint32_t i = request("POST", "/api/v1/input", "{\"button\":\"cross\",\"hold\":[\"r2\"]}", NULL);
  TEST_ASSERT_EQUAL_INT(200, reply_for(i)->status);
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "updatedPermissions"));  // R2 chord via API
  uint32_t p = request("GET", "/api/v1/screen.ppm", NULL, NULL);
  TEST_ASSERT_EQUAL_STRING("image/x-portable-pixmap", reply_for(p)->content_type);
  TEST_ASSERT_EQUAL_MEMORY("P6\n64 32\n255\n", reply_for(p)->body, 13);
}

// ---------------------------------------------------------------- golden frames (time fixed at t=0 phase)

static void render_golden(const char* name) {
  fb_t fb;
  app_render(&app, &fb, 0);
  golden_check(&fb, name);
}

static void test_golden_quick_replies(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  press(BTN_SQUARE, 0);
  render_golden("claude_home_waiting");  // □ lit in the footer
  post("/hooks/decide", "stop", "mac-a");
  render_golden("claude_quick_replies");
  press(BTN_TRIANGLE, 0);
  post("/hooks/decide", "permission_request_write", "mac-a");
  press(BTN_RIGHT, 0);  // focus EDITS
  render_golden("claude_permission_edits");
  press(BTN_TRIANGLE, 0);
  post("/hooks", "user_prompt_submit", "mac-a");
  post("/hooks", "pre_tool_use_bash", "mac-a");
  app.focus_session = 0;  // the session that's running Bash
  app_set_focus(&app, "mac-a", app.sessions[0].id, "tests", now);
  render_golden("claude_home_focus");
}

static void test_golden_views(void) {
  render_golden("claude_empty");
  post("/hooks", "session_start", "mac-a");
  post("/hooks", "user_prompt_submit", "mac-a");
  post("/hooks", "pre_tool_use_bash", "mac-a");
  post("/hooks", "session_start", "mac-b");
  { fb_t fb; app_render(&app, &fb, 23000); golden_check(&fb, "claude_home_tool"); }  // 22s into the turn
  post("/hooks", "stop", "mac-b");
  press(BTN_R1, 0);  // → mac-b: done, 2 background tasks
  render_golden("claude_home_done_bg");
  press(BTN_R1, 0);
  post("/hooks/decide", "permission_request_bash", "mac-a");
  render_golden("claude_permission");
  press(BTN_RIGHT, 0);
  press(BTN_RIGHT, 0);
  render_golden("claude_permission_focus_no");
  press(BTN_RIGHT, 0);  // back to YES
  post("/hooks/decide", "pre_tool_use_ask", "mac-b");
  press(BTN_R1, 0);  // next prompt: the question
  render_golden("claude_question");
  press(BTN_PS, 0);
  render_golden("claude_menu");
}


static uint32_t request_trusted(const char* method, const char* path, const char* body) {
  http_req_t r = {.method = method, .path = path, .body = body, .body_len = body ? strlen(body) : 0,
                  .req_id = next_id++, .trusted = true};
  router_handle(&app, &r, now, &fx);
  return r.req_id;
}

// Over WiFi (untrusted) a token gates everything but a minimal health; the USB tether is trusted.
static void test_router_wifi_auth(void) {
  snprintf(app.token, sizeof(app.token), "s3cret");
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt.local");
  uint32_t h = request("GET", "/api/v1/health", NULL, NULL);
  TEST_ASSERT_NOT_NULL(strstr(reply_for(h)->body, "\"authed\":false"));
  TEST_ASSERT_NULL(strstr(reply_for(h)->body, "sessions"));      // nothing about your sessions
  TEST_ASSERT_NULL(strstr(reply_for(h)->body, "192.168.1.42"));  // nor the network
  uint32_t h2 = request("GET", "/api/v1/health", NULL, "s3cret");
  TEST_ASSERT_NOT_NULL(strstr(reply_for(h2)->body, "\"ip\":\"192.168.1.42\""));
  TEST_ASSERT_NOT_NULL(strstr(reply_for(h2)->body, "\"sessions\":0"));
  // a decision without a token: 401 at once, never parked, never shown
  size_t n;
  char* body = fixture("permission_request_bash", &n);
  http_req_t r = {.method = "POST", .path = "/hooks/decide", .body = body, .body_len = n, .host = "evil", .req_id = next_id++};
  router_handle(&app, &r, now, &fx);
  free(body);
  TEST_ASSERT_EQUAL_INT(401, reply_for(r.req_id)->status);
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  // pressing buttons remotely is the dangerous one
  uint32_t i = request("POST", "/api/v1/input", "{\"button\":\"cross\"}", "S3CRET");
  TEST_ASSERT_EQUAL_INT(401, reply_for(i)->status);
  TEST_ASSERT_EQUAL_INT(401, reply_for(request("GET", "/api/v1/state", NULL, "s3cre"))->status);
  TEST_ASSERT_EQUAL_INT(401, reply_for(request("GET", "/api/v1/screen.ppm", NULL, NULL))->status);
  TEST_ASSERT_EQUAL_INT(401, reply_for(request("POST", "/api/v1/reset", "", "s3cretX"))->status);
  // USB tether: trusted without a token
  TEST_ASSERT_EQUAL_INT(200, reply_for(request_trusted("GET", "/api/v1/state", NULL))->status);
  uint32_t th = request_trusted("GET", "/api/v1/health", NULL);
  TEST_ASSERT_NOT_NULL(strstr(reply_for(th)->body, "\"authed\":true"));
}

static void test_network_row_and_boot_address(void) {
  menu_item_t items[APP_MENU_MAX];
  TEST_ASSERT_EQUAL_INT(4, app_menu_items(&app, items, APP_MENU_MAX));  // sim / no WiFi: no NETWORK row
  app_set_network(&app, "joining", "", "claude-tidbyt.local");
  TEST_ASSERT_EQUAL_INT(5, app_menu_items(&app, items, APP_MENU_MAX));
  TEST_ASSERT_EQUAL(MENU_INFO_NETWORK, items[4].kind);
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt.local");
  render_golden("claude_empty_wifi");  // boot screen: address to type into Claude
  press(BTN_PS, 0);
  press(BTN_UP, 0);  // wraps to the last row: network
  TEST_ASSERT_EQUAL_INT(4, app.menu_cursor);
  render_golden("claude_menu_network");
  press(BTN_CROSS, 0);  // ✕ on NETWORK = info screen; never touches the radio or the controller
  TEST_ASSERT_EQUAL(VIEW_NET, app.view);
  for (int i = 0; i < fx.n; i++) TEST_ASSERT_FALSE(fx.v[i].kind == FX_WIFI);
  render_golden("network_info");
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
}

static fx_t* find_wifi_fx(wifi_op_t op) {
  for (int i = 0; i < fx.n; i++)
    if (fx.v[i].kind == FX_WIFI && fx.v[i].wifi_op == op) return &fx.v[i];
  return NULL;
}

static uint32_t req_link(const char* method, const char* path, const char* body, bool setup_link, bool trusted) {
  http_req_t r = {.method = method, .path = path, .body = body, .body_len = body ? strlen(body) : 0,
                  .req_id = next_id++, .setup_link = setup_link, .trusted = trusted};
  router_handle(&app, &r, now, &fx);
  return r.req_id;
}

static void test_wifi_setup_screen_and_join(void) {
  snprintf(app.token, sizeof(app.token), "secret");  // like the device: token required on the LAN
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "", "", "");
  app_set_network(&app, "setup", "", "claude-tidbyt.local");
  TEST_ASSERT_EQUAL(VIEW_SETUP, app.view);  // no WiFi saved → the setup screen comes up by itself
  render_golden("setup_screen");
  const char* ssids[] = {"HomeNet", "Cafe"};
  int8_t rssi[] = {-48, -77};
  bool secure[] = {true, false};
  app_set_scan(&app, 2, ssids, rssi, secure);

  // the page and its API answer on the setup network, without a token
  uint32_t id = req_link("GET", "/", NULL, true, false);
  TEST_ASSERT_EQUAL_INT(200, reply_for(id)->status);
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "Claude Tidbyt"));
  id = req_link("GET", "/api/v1/wifi", NULL, true, false);
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "\"HomeNet\""));
  TEST_ASSERT_NULL(strstr(reply_for(id)->body, "48271936"));  // never echoes passwords
  // nothing else is reachable from the setup network
  id = req_link("GET", "/api/v1/state", NULL, true, false);
  TEST_ASSERT_EQUAL_INT(403, reply_for(id)->status);
  id = req_link("POST", "/hooks", "{}", true, false);
  TEST_ASSERT_EQUAL_INT(403, reply_for(id)->status);
  // and WiFi can't be changed from the LAN, even with the token
  http_req_t lan = {.method = "POST", .path = "/api/v1/wifi", .body = "{\"ssid\":\"Evil\",\"password\":\"12345678\"}",
                    .req_id = next_id++, .token = "secret"};
  lan.body_len = strlen(lan.body);
  router_handle(&app, &lan, now, &fx);
  TEST_ASSERT_EQUAL_INT(403, reply_for(lan.req_id)->status);
  TEST_ASSERT_NULL(find_wifi_fx(WIFI_JOIN));
  id = req_link("GET", "/setup", NULL, false, false);
  TEST_ASSERT_EQUAL_INT(403, reply_for(id)->status);

  // bad input
  id = req_link("POST", "/api/v1/wifi", "{\"ssid\":\"HomeNet\",\"password\":\"short\"}", true, false);
  TEST_ASSERT_EQUAL_INT(400, reply_for(id)->status);
  // join: the password goes to the effect only
  id = req_link("POST", "/api/v1/wifi", "{\"ssid\":\"HomeNet\",\"password\":\"correct horse\"}", true, false);
  TEST_ASSERT_EQUAL_INT(200, reply_for(id)->status);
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

static void test_circle_on_setup_screen(void) {
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "", "", "");
  app_set_network(&app, "setup", "", "claude-tidbyt.local");
  press(BTN_CIRCLE, 0);  // ○ closes the app: setup network off (it's only up while the app is open)
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_NOT_NULL(find_wifi_fx(WIFI_SETUP_OFF));
  fx_free(&fx);
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "HomeNet", "", "");
  app_wifi_setup(&app, true, &fx);
  press(BTN_CIRCLE, 0);  // WiFi saved: ○ cancels setup
  TEST_ASSERT_NOT_NULL(find_wifi_fx(WIFI_SETUP_OFF));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_status_flow_replies_immediately);
  RUN_TEST(test_same_session_id_on_two_machines_is_two_sessions);
  RUN_TEST(test_permission_is_parked_then_allowed_with_cross);
  RUN_TEST(test_permission_deny_with_triangle);
  RUN_TEST(test_permission_always_allow_with_r2_cross);
  RUN_TEST(test_arrows_move_focus_and_cross_presses_it);
  RUN_TEST(test_ps_backs_out_and_cross_reopens);
  RUN_TEST(test_queue_of_prompts_across_machines);
  RUN_TEST(test_timeout_answers_empty_so_terminal_asks);
  RUN_TEST(test_client_closed_clears_without_reply);
  RUN_TEST(test_session_end_releases_its_prompts);
  RUN_TEST(test_question_picker_two_questions);
  RUN_TEST(test_question_decline_with_triangle);
  RUN_TEST(test_decide_endpoint_ignores_non_decisions);
  RUN_TEST(test_reset_clears_sessions_and_releases_prompts);
  RUN_TEST(test_ps_opens_home_menu_with_sessions_and_apps);
  RUN_TEST(test_prompt_interrupts_menu_and_controller_test);
  RUN_TEST(test_circle_while_working_stops_at_next_hook);
  RUN_TEST(test_stop_on_pre_tool_use_also_denies_the_tool);
  RUN_TEST(test_new_prompt_cancels_a_pending_stop);
  RUN_TEST(test_circle_on_a_prompt_is_back);
  RUN_TEST(test_cross_with_nothing_to_do_shows_a_hint);
  RUN_TEST(test_ps_leaves_prompt_unanswered);
  RUN_TEST(test_stop_finishes_normally_unless_waiting);
  RUN_TEST(test_square_waits_and_quick_reply_continues);
  RUN_TEST(test_thats_all_and_triangle_let_claude_finish);
  RUN_TEST(test_stop_not_held_while_a_prompt_is_open);
  RUN_TEST(test_always_on_a_file_write_switches_to_accept_edits);
  RUN_TEST(test_focus_word_replaces_spinner_word);
  RUN_TEST(test_focus_creates_unknown_session_and_rejects_bad_input);
  RUN_TEST(test_quiet_session_stops_pretending);
  RUN_TEST(test_wifi_setup_screen_and_join);
  RUN_TEST(test_circle_on_setup_screen);
  RUN_TEST(test_snake_plays_eats_and_crashes);
  RUN_TEST(test_pair_app_searches_only_while_open);
  RUN_TEST(test_status_page_is_open_and_shallow);
  RUN_TEST(test_mcp_server_handshake_and_tools);
  RUN_TEST(test_power_on_pairing_window);
  RUN_TEST(test_pairing_approve_gives_this_computer_its_own_token);
  RUN_TEST(test_pairing_no_cooldown_and_expiry);
  RUN_TEST(test_pairing_computers_app_removes_a_computer);
  RUN_TEST(test_pairing_full_list_replaces_oldest_and_load);
  RUN_TEST(test_router_auth_and_errors);
  RUN_TEST(test_golden_quick_replies);
  RUN_TEST(test_router_input_and_state_and_screen);
  RUN_TEST(test_golden_views);
  RUN_TEST(test_router_wifi_auth);
  RUN_TEST(test_network_row_and_boot_address);
  return UNITY_END();
}
