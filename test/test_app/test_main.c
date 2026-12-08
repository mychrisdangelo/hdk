// The reducer (core/app.c) and the screens it draws: sessions, prompts, the button grammar, apps, timers.
// Driven like the shells drive it (HTTP through the router, presses, ticks). HTTP API details: test_router.
#include "../harness.h"
#include "core/api_json.h"
#include "core/app_internal.h"
#include "core/jsontrim.h"
#include "core/names.h"
#include "core/pairing.h"
#include "core/ui/text.h"

#define PERM_EXTRA "\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"ls\"}"

// ================================================================ sessions & status hooks

static void test_status_hooks_drive_the_session_through_a_turn(void) {
  uint32_t a = post("/hooks", "session_start", "mac-a");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(a));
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

static void test_bash_description_is_shown_instead_of_the_command(void) {
  hook("/hooks", "PreToolUse", "s1", "mac-a",
       "\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"pio test -e native 2>&1 | tail\",\"description\":\"Run unit tests\"}");
  TEST_ASSERT_EQUAL_STRING("Run unit tests", app.sessions[0].detail);
  uint32_t id = hook("/hooks/decide", "PermissionRequest", "s1", "mac-a",
                     "\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"rm -rf build\",\"description\":\"Clean\"}");
  TEST_ASSERT_NULL(reply_for(id));
  const pending_t* p = &app.pending[app.focus_pending];  // the prompt keeps both: summary on line 2, command on 3
  TEST_ASSERT_EQUAL_STRING("Clean", p->summary);
  TEST_ASSERT_EQUAL_STRING("rm -rf build", p->detail);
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

// Regression: X-Tidbyt-Host is stored truncated (19 chars); the lookup compared the raw header, so a long
// machine name ("Christophers-MacBook-Pro") opened a new session on every hook until the table overflowed.
static void test_long_machine_name_stays_one_session(void) {
  const char* host = "Christophers-MacBook-Pro-2024";
  post("/hooks", "session_start", host);
  post("/hooks", "user_prompt_submit", host);
  post("/hooks", "pre_tool_use_bash", host);
  TEST_ASSERT_EQUAL_INT(1, app_session_count(&app));
  TEST_ASSERT_EQUAL(SESS_TOOL, app.sessions[0].status);
  uint32_t id = post("/hooks/decide", "permission_request_bash", host);
  post("/hooks", "session_end", host);  // must find the session to release its prompt
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
}

static void test_overlong_session_id_stays_one_session(void) {
  const char* sid = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789";  // 58 chars, stored 47
  hook("/hooks", "UserPromptSubmit", sid, "mac-a", "\"prompt\":\"hi\"");
  hook("/hooks", "Stop", sid, "mac-a", NULL);
  TEST_ASSERT_EQUAL_INT(1, app_session_count(&app));
  TEST_ASSERT_EQUAL(SESS_DONE, app.sessions[0].status);
  TEST_ASSERT_TRUE(app_set_focus(&app, "mac-a", sid, "x", now) == 0);  // same id → same session
  TEST_ASSERT_EQUAL_INT(1, app_session_count(&app));
}

static void test_unknown_hook_event_is_answered_and_ignored(void) {
  uint32_t id = hook("/hooks", "SomethingNew", "s1", "mac-a", NULL);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
  TEST_ASSERT_EQUAL(SESS_IDLE, app.sessions[0].status);
  id = hook("/hooks/decide", "SomethingNew", "s1", "mac-a", NULL);  // nothing to decide: never parked
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
}

static void test_subagent_count_never_goes_negative(void) {
  hook("/hooks", "SubagentStart", "s1", "mac-a", NULL);
  hook("/hooks", "SubagentStop", "s1", "mac-a", NULL);
  hook("/hooks", "SubagentStop", "s1", "mac-a", NULL);  // out of order / duplicate
  TEST_ASSERT_EQUAL_INT(0, app.sessions[0].subagents);
}

static void fill_sessions(int first, int last) {  // s<first>..s<last>, one per ms so the oldest is s<first>
  char sid[16];
  for (int i = first; i <= last; i++) {
    snprintf(sid, sizeof(sid), "s%02d", i);
    now++;
    hook("/hooks", "SessionStart", sid, "mac-a", NULL);
    fx_free(&fx);  // the effect list holds FX_MAX entries per call; tests that loop must drain it
  }
}

static void test_full_session_table_evicts_the_least_recent_session(void) {
  fill_sessions(1, APP_MAX_SESSIONS);
  TEST_ASSERT_EQUAL_INT(APP_MAX_SESSIONS, app_session_count(&app));
  now++;
  hook("/hooks", "SessionStart", "s01", "mac-a", NULL);  // touch s01: now s02 is the oldest
  fill_sessions(APP_MAX_SESSIONS + 1, APP_MAX_SESSIONS + 1);
  TEST_ASSERT_EQUAL_INT(APP_MAX_SESSIONS, app_session_count(&app));
  TEST_ASSERT_TRUE(session_by_id("s01") >= 0);
  TEST_ASSERT_TRUE(session_by_id("s02") < 0);
  TEST_ASSERT_TRUE(session_by_id("s13") >= 0);
}

static void test_eviction_never_drops_a_session_waiting_on_you(void) {
  uint32_t id = hook("/hooks/decide", "PermissionRequest", "s01", "mac-a", PERM_EXTRA);  // oldest, but waiting
  fill_sessions(2, APP_MAX_SESSIONS + 1);
  TEST_ASSERT_EQUAL_INT(APP_MAX_SESSIONS, app_session_count(&app));
  TEST_ASSERT_TRUE(session_by_id("s01") >= 0);
  TEST_ASSERT_TRUE(session_by_id("s02") < 0);
  TEST_ASSERT_NULL(reply_for(id));  // still parked
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
}

static void test_session_end_releases_its_prompts(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  post("/hooks", "session_end", "mac-a");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
}

static void test_reset_clears_sessions_and_releases_prompts(void) {
  post("/hooks", "session_start", "mac-a");
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-b");
  uint32_t r = request("POST", "/api/v1/reset", "", NULL);
  TEST_ASSERT_EQUAL_INT(200, status_of(r));
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

// ================================================================ permission prompts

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

static void test_triangle_denies_a_permission(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_EQUAL_STRING("deny", behavior(reply_for(id)));
  TEST_ASSERT_NULL(strstr(body_of(id), "interrupt"));  // a plain NO: Claude carries on without that tool
}

static void test_r2_cross_is_always_allow(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_CROSS, BTN_R2);
  fx_t* r = reply_for(id);
  TEST_ASSERT_EQUAL_STRING("allow", behavior(r));
  TEST_ASSERT_NOT_NULL(strstr(r->body, "updatedPermissions"));
}

static void test_arrows_move_the_underline_and_cross_presses_it(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");  // has a suggestion → YES ALWAYS NO
  TEST_ASSERT_EQUAL_INT(3, app_permission_buttons(&app.pending[app.focus_pending]));
  press(BTN_RIGHT, 0);
  press(BTN_RIGHT, 0);  // → NO
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("deny", behavior(reply_for(id)));
  id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_LEFT, 0);  // wraps YES → NO
  press(BTN_LEFT, 0);  // → ALWAYS
  press(BTN_CROSS, 0);
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "updatedPermissions"));
}

static void test_prompt_without_a_suggestion_offers_only_yes_and_no(void) {
  uint32_t id = hook("/hooks/decide", "PermissionRequest", "s1", "mac-a", PERM_EXTRA);
  const pending_t* p = &app.pending[app.focus_pending];
  TEST_ASSERT_EQUAL_INT(2, app_permission_buttons(p));
  TEST_ASSERT_EQUAL(PB_YES, app_permission_button(p, 0));
  TEST_ASSERT_EQUAL(PB_NO, app_permission_button(p, 1));
  press(BTN_DOWN, 0);
  press(BTN_DOWN, 0);  // wraps back to YES
  TEST_ASSERT_EQUAL_INT(0, p->cursor);
  press(BTN_CROSS, BTN_R2);  // R2 chord without a rule to save: plain allow
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
  TEST_ASSERT_NULL(strstr(body_of(id), "updatedPermissions"));
}

static void test_always_on_a_file_write_is_edits_for_the_session(void) {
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
  post("/hooks/decide", "permission_request_bash", "mac-a");  // a Bash rule is still ALWAYS
  TEST_ASSERT_FALSE(app_always_is_accept_edits(&app.pending[app.focus_pending]));
}

static void test_prompts_from_several_machines_are_answered_oldest_first(void) {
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

static void test_l1_r1_flip_between_waiting_prompts(void) {
  uint32_t a = post("/hooks/decide", "permission_request_bash", "mac-a");
  uint32_t b = post("/hooks/decide", "permission_request_bash", "mac-b");
  int first = app.focus_pending;
  press(BTN_R1, 0);
  TEST_ASSERT_NOT_EQUAL(first, app.focus_pending);
  press(BTN_R1, 0);  // no wrap at the end: stays on the newest
  press(BTN_CROSS, 0);
  TEST_ASSERT_NOT_NULL(reply_for(b));
  TEST_ASSERT_NULL(reply_for(a));
  press(BTN_L1, 0);  // only one left: nothing to flip to
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_EQUAL_STRING("deny", behavior(reply_for(a)));
}

static void test_cross_on_home_opens_this_sessions_prompt_first(void) {
  uint32_t a = post("/hooks/decide", "permission_request_bash", "mac-a");  // older, other machine
  uint32_t b = post("/hooks/decide", "permission_request_bash", "mac-b");
  press(BTN_CIRCLE, 0);  // back to Home on mac-a's session
  app.focus_session = app.pending[1].session;  // look at mac-b's session
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  press(BTN_CROSS, 0);
  TEST_ASSERT_NOT_NULL(reply_for(b));  // this session's prompt, not the oldest overall
  TEST_ASSERT_NULL(reply_for(a));
}

// APP_MAX_PENDING parked at once: one more is answered {} at once so the terminal asks instead (never dropped).
static void test_full_prompt_table_answers_the_extra_prompt_at_once(void) {
  uint32_t ids[APP_MAX_PENDING + 1];
  for (int i = 0; i <= APP_MAX_PENDING; i++) ids[i] = post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_EQUAL_INT(APP_MAX_PENDING, app_pending_count(&app));
  for (int i = 0; i < APP_MAX_PENDING; i++) TEST_ASSERT_NULL(reply_for(ids[i]));
  TEST_ASSERT_EQUAL_STRING("{}", body_of(ids[APP_MAX_PENDING]));
  for (int i = 0; i < APP_MAX_PENDING; i++) {  // all answerable, oldest first
    fx_free(&fx);
    press(BTN_CROSS, 0);
    TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(ids[i])));
  }
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  fx_free(&fx);
  uint32_t again = post("/hooks/decide", "permission_request_bash", "mac-a");  // room again
  TEST_ASSERT_NULL(reply_for(again));
}

static void test_timeout_answers_empty_so_the_terminal_asks(void) {
  app.decide_timeout_ms = 5000;
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  now += 4999;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_NULL(reply_for(id));
  now += 1;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
}

static void test_each_prompt_times_out_on_its_own_deadline(void) {
  app.decide_timeout_ms = 5000;
  uint32_t a = post("/hooks/decide", "permission_request_bash", "mac-a");
  now += 3000;
  uint32_t b = post("/hooks/decide", "permission_request_bash", "mac-b");
  now += 2000;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_NOT_NULL(reply_for(a));
  TEST_ASSERT_NULL(reply_for(b));
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);  // b is shown now
  now += 3000;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL_STRING("{}", body_of(b));
}

// Uptime in ms wraps after 49.7 days; a prompt parked just before must still time out on schedule.
static void test_prompt_timeout_survives_uptime_wraparound(void) {
  now = 0xFFFFFFFFu - 1000;
  app.decide_timeout_ms = 5000;
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  now += 4000;  // wrapped past 0
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_NULL(reply_for(id));
  now += 1000;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
}

static void test_client_hangup_clears_the_prompt_without_a_reply(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  app_on_request_closed(&app, id, now, &fx);
  TEST_ASSERT_NULL(reply_for(id));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  app_on_request_closed(&app, 999, now, &fx);  // unknown request: nothing happens
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_REPLY));
}

// ================================================================ AskUserQuestion

static void test_question_picker_answers_two_questions(void) {
  uint32_t status = post("/hooks", "pre_tool_use_ask", "mac-a");  // status copy (matcher "*")
  TEST_ASSERT_EQUAL_STRING("{}", body_of(status));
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
  cJSON* root = parse(reply_for(id));
  cJSON* ans = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(root, "hookSpecificOutput"), "updatedInput"), "answers");
  TEST_ASSERT_EQUAL_STRING("Vue", cJSON_GetObjectItem(ans, "Which framework should the dashboard use?")->valuestring);
  TEST_ASSERT_EQUAL_STRING("Tests, CI", cJSON_GetObjectItem(ans, "Which extras do you want?")->valuestring);
  cJSON_Delete(root);
}

static void test_multi_select_sends_only_with_something_chosen(void) {
  uint32_t id = post("/hooks/decide", "pre_tool_use_ask", "mac-a");
  press(BTN_UP, 0);     // wraps to Svelte
  TEST_ASSERT_EQUAL_INT(2, app.pending[app.focus_pending].cursor);
  press(BTN_CROSS, 0);  // q1 = Svelte → q2 (multi)
  TEST_ASSERT_EQUAL_INT(0, app.pending[app.focus_pending].cursor);
  press(BTN_SQUARE, 0);  // nothing ticked: □ does nothing
  TEST_ASSERT_NULL(reply_for(id));
  press(BTN_CROSS, 0);
  press(BTN_CROSS, 0);  // tick + untick Tests
  press(BTN_SQUARE, 0);
  TEST_ASSERT_NULL(reply_for(id));
  press(BTN_DOWN, 0);
  press(BTN_CROSS, 0);  // Docs
  press(BTN_SQUARE, 0);
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"Which extras do you want?\":\"Docs\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"Svelte\""));
}

static void test_triangle_declines_a_question(void) {
  uint32_t id = post("/hooks/decide", "pre_tool_use_ask", "mac-a");
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
}

static void test_question_without_questions_is_not_parked(void) {
  uint32_t id = hook("/hooks/decide", "PreToolUse", "s1", "mac-a",
                     "\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[]}");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
  id = hook("/hooks/decide", "PreToolUse", "s1", "mac-a", "\"tool_name\":\"AskUserQuestion\",\"tool_input\":\"oops\"");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
}

static void test_decide_endpoint_ignores_non_decisions(void) {
  uint32_t id = post("/hooks/decide", "pre_tool_use_bash", "mac-a");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
}

// ================================================================ button grammar: ○ back, PS menu, ✕ stop

// ○ is "back" on every screen; it never answers a prompt and never stops Claude. Diagnostics tests it instead.
static void test_circle_is_back_on_every_screen(void) {
  post("/hooks", "user_prompt_submit", "mac-a");  // a working session
  fx_free(&fx);
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);  // Home → menu
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);  // menu → Home
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);  // ✕ on a working session never leads to stopping
  open_stop();
  TEST_ASSERT_EQUAL(VIEW_STOP, app.view);
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);  // STOP CLAUDE? → Home, nothing stopped
  TEST_ASSERT_FALSE(app.sessions[0].stop_requested);
  static const menu_kind_t apps[] = {MENU_APP_SNAKE, MENU_APP_PAIR};  // NETWORK: test_network_row_opens_the_network_level
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt.local");
  for (size_t i = 0; i < sizeof(apps) / sizeof(apps[0]); i++) {
    open_app(apps[i]);
    TEST_ASSERT_NOT_EQUAL(VIEW_MENU, app.view);
    press(BTN_CIRCLE, 0);
    TEST_ASSERT_EQUAL(VIEW_MENU, app.view);  // apps → menu
  }
  open_app(MENU_APP_CONTROLLER);
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_DIAG, app.view);  // controller test: ○ is a button under test
  app_boot_window(&app, now, 30000, true);
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);  // power-on countdown: any press skips it
  TEST_ASSERT_FALSE(app.sessions[0].stop_requested);
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_REPLY));
}

static void test_ps_opens_the_menu_from_every_screen(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  static const menu_kind_t apps[] = {MENU_APP_SNAKE, MENU_APP_PAIR, MENU_APP_CONTROLLER};
  for (size_t i = 0; i < sizeof(apps) / sizeof(apps[0]); i++) {
    open_app(apps[i]);
    press(BTN_PS, 0);
    TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  }
  press(BTN_CIRCLE, 0);
  press(BTN_CROSS, 0);  // STOP CLAUDE?
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_FALSE(app.sessions[0].stop_requested);
  app_boot_window(&app, now, 30000, true);
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
}

static void test_ps_menu_lists_sessions_then_apps(void) {
  post("/hooks", "session_start", "mac-a");
  post("/hooks", "session_start", "mac-b");
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_INT(15, n);  // 2 sessions + Controller test + Pair + Snake + Lander + Dustrun + Prism + Digdash + Puck duel + Screensaver + Computers + Controller settings + Settings + About
  TEST_ASSERT_EQUAL(MENU_SESSION, items[0].kind);
  TEST_ASSERT_EQUAL(MENU_SESSION, items[1].kind);
  TEST_ASSERT_EQUAL(MENU_APP_CONTROLLER, items[2].kind);
  TEST_ASSERT_EQUAL(MENU_APP_PAIR, items[3].kind);
  TEST_ASSERT_EQUAL(MENU_APP_SNAKE, items[4].kind);
  TEST_ASSERT_EQUAL(MENU_APP_LANDER, items[5].kind);  // the games sit together
  TEST_ASSERT_EQUAL(MENU_APP_DUSTRUN, items[6].kind);
  TEST_ASSERT_EQUAL(MENU_APP_PRISM, items[7].kind);
  TEST_ASSERT_EQUAL(MENU_APP_DIGDASH, items[8].kind);
  TEST_ASSERT_EQUAL(MENU_APP_PUCK, items[9].kind);
  TEST_ASSERT_EQUAL(MENU_APP_SAVER, items[10].kind);
  TEST_ASSERT_EQUAL(MENU_APP_COMPUTERS, items[11].kind);
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt.local");
  TEST_ASSERT_EQUAL_INT(16, app_menu_items(&app, items, APP_MENU_MAX));
  TEST_ASSERT_EQUAL(MENU_INFO_NETWORK, items[12].kind);  // NETWORK (only on a build with WiFi), Controller settings,
  TEST_ASSERT_EQUAL(MENU_APP_PADSET, items[13].kind);
  TEST_ASSERT_EQUAL(MENU_APP_SETTINGS, items[14].kind);
  TEST_ASSERT_EQUAL(MENU_APP_ABOUT, items[15].kind);  // ABOUT last
  TEST_ASSERT_EQUAL_INT(3, app_menu_items(&app, items, 3));  // never writes past `max`
}

static void test_menu_cursor_moves_wraps_and_remembers_the_session(void) {
  post("/hooks", "session_start", "mac-a");
  post("/hooks", "session_start", "mac-b");
  press(BTN_PS, 0);
  menu_item_t items[APP_MENU_MAX];
  app_menu_items(&app, items, APP_MENU_MAX);
  app.menu_cursor = 0;
  press(BTN_UP, 0);  // wraps to the last row: About
  TEST_ASSERT_EQUAL_INT(14, app.menu_cursor);
  press(BTN_DOWN, 0);  // wrap → first session
  press(BTN_DOWN, 0);  // → second session
  press(BTN_CROSS, 0);  // its submenu
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_SESSION, app.menu_level);
  press(BTN_CROSS, 0);  // OPEN
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_EQUAL_INT(items[1].session, app.focus_session);
  press(BTN_CIRCLE, 0);  // ○ on a session → menu, at that session
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_INT(1, app.menu_cursor);
}

static void test_menu_selection_follows_its_item_when_rows_move(void) {
  post("/hooks", "session_start", "mac-a");
  press(BTN_PS, 0);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  while (items[app.menu_cursor].kind != MENU_APP_SNAKE) {
    press(BTN_DOWN, 0);
    n = app_menu_items(&app, items, APP_MENU_MAX);
  }
  post("/hooks", "session_start", "mac-b");      // a new session row appears above, while the menu is open
  post("/hooks", "user_prompt_submit", "mac-a"); // and the focused session starts working (STOP row appears)
  n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL(MENU_APP_SNAKE, items[app_menu_resolve(&app, items, n)].kind);  // drawn on SNAKE still
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_SNAKE, app.view);  // opens the app you were on, not a Claude session
}

static void test_menu_survives_a_session_ending_under_the_cursor(void) {
  post("/hooks", "session_start", "mac-a");
  post("/hooks", "session_start", "mac-b");
  press(BTN_PS, 0);
  app.menu_cursor = 14;  // About, the last row
  post("/hooks", "session_end", "mac-b");  // 14 rows now: the cursor points past the end
  fb_t fb;
  app_render(&app, &fb, now);  // must not read past the list
  press(BTN_DOWN, 0);
  TEST_ASSERT_TRUE(app.menu_cursor >= 0 && app.menu_cursor < 14);
  app.menu_cursor = 13;
  press(BTN_CROSS, 0);  // clamped to the last row (About), not garbage
  TEST_ASSERT_EQUAL(VIEW_ABOUT, app.view);
}

// ================================================================ the menu stack (HOME → session → MODE / WORD)

// HOME lists every session (one row each) then the apps; there is no STOP row at the top any more.
static void test_home_menu_has_no_stop_row_only_sessions_and_apps(void) {
  post("/hooks", "user_prompt_submit", "mac-a");  // working
  post("/hooks", "session_start", "mac-b");
  press(BTN_PS, 0);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  for (int i = 0; i < n; i++) TEST_ASSERT_NOT_EQUAL(MENU_SESSION_STOP, items[i].kind);
  TEST_ASSERT_EQUAL(MENU_SESSION, items[0].kind);
  TEST_ASSERT_EQUAL(MENU_SESSION, items[1].kind);
  TEST_ASSERT_EQUAL(MENU_APP_CONTROLLER, items[2].kind);
}

// STOP is in the session's submenu only while it works; an idle session offers OPEN · MODE · WORD.
static void test_session_submenu_rows_follow_the_session(void) {
  post("/hooks", "session_start", "mac-a");
  open_session_menu();
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_INT(4, n);
  TEST_ASSERT_EQUAL(MENU_SESSION_OPEN, items[0].kind);
  TEST_ASSERT_EQUAL(MENU_SESSION_OPEN_BIG, items[1].kind);  // straight into READ (big letters)
  TEST_ASSERT_EQUAL(MENU_SESSION_MODE, items[2].kind);
  TEST_ASSERT_EQUAL(MENU_SESSION_WORD, items[3].kind);
  render_golden("claude_session_menu_idle");
  post("/hooks", "user_prompt_submit", "mac-a");  // starts working while the submenu is open: STOP appears
  n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_INT(5, n);
  TEST_ASSERT_EQUAL(MENU_SESSION_STOP, items[2].kind);
  TEST_ASSERT_EQUAL(MENU_SESSION_OPEN, items[app_menu_resolve(&app, items, n)].kind);  // still on OPEN
}

// ○ climbs one level at a time; each level keeps its own selection.
static void test_circle_climbs_the_menu_one_level_at_a_time(void) {
  post("/hooks", "session_start", "mac-a");
  post("/hooks", "session_start", "mac-b");
  press(BTN_PS, 0);
  press(BTN_DOWN, 0);  // second session
  int home_cursor = app.menu_cursor;
  press(BTN_CROSS, 0);  // its submenu
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_SESSION, app.menu_level);
  press(BTN_DOWN, 0);  // OPEN BIG
  press(BTN_DOWN, 0);  // MODE
  press(BTN_CROSS, 0);  // the MODE picker
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_MODE, app.menu_level);
  TEST_ASSERT_EQUAL_INT(2, app.menu_depth);
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_SESSION, app.menu_level);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL(MENU_SESSION_MODE, items[app_menu_resolve(&app, items, n)].kind);  // remembered
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_HOME, app.menu_level);
  TEST_ASSERT_EQUAL_INT(home_cursor, app.menu_cursor);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  press(BTN_PS, 0);  // PS anywhere in the menu: back to the top
  TEST_ASSERT_EQUAL_INT(0, app.menu_depth);
}

// ○ on HOME goes back to the app PS was pressed in.
static void test_circle_on_home_returns_to_the_app_you_came_from(void) {
  open_app(MENU_APP_SNAKE);
  TEST_ASSERT_EQUAL(VIEW_SNAKE, app.view);
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_SNAKE, app.view);
  open_app(MENU_APP_PAIR);
  fx_free(&fx);
  press(BTN_PS, 0);  // leaving PAIR CONTROLLER turns the search off…
  TEST_ASSERT_EQUAL_INT(0, last_fx(FX_BT_PAIR)->rumble_ms);
  press(BTN_CIRCLE, 0);  // …and coming back turns it on again
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  TEST_ASSERT_EQUAL_INT(1, last_fx(FX_BT_PAIR)->rumble_ms);
}

// MODE: the pick waits for the session's next YES, then rides on it as a setMode update.
static void test_mode_pick_rides_on_the_next_yes(void) {
  post("/hooks", "session_start", "mac-a");  // mode "default"
  open_session_menu();
  menu_select(MENU_SESSION_MODE, -1);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_MODE, app.menu_level);
  render_golden("claude_mode_menu");
  menu_select(MENU_MODE_PICK, -1);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_INT(4, n);  // DEFAULT · ACCEPT EDITS · PLAN · AUTO
  app.menu_cursor = 2;  // PLAN
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_SESSION, app.menu_level);  // back up to the session
  TEST_ASSERT_EQUAL_STRING("plan", app.sessions[0].mode_next);
  render_golden("claude_session_menu_mode_next");
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_CROSS, 0);  // YES
  const char* body = body_of(id);
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
  TEST_ASSERT_NOT_NULL(strstr(body, "\"setMode\""));
  TEST_ASSERT_NOT_NULL(strstr(body, "\"plan\""));
  TEST_ASSERT_EQUAL_STRING("", app.sessions[0].mode_next);  // sent once
  id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_CROSS, 0);
  TEST_ASSERT_NULL(strstr(body_of(id), "setMode"));
}

// MODE without a permission prompt (auto mode never asks): the main agent's next safe tool step is made to ask, and
// that PermissionRequest is answered at once with allow + setMode. Verified against real Claude Code (test/e2e).
#define READ_IN "\"tool_name\":\"Read\",\"tool_input\":{\"file_path\":\"/x/proj/a.txt\"}"
static void test_mode_applies_at_the_next_safe_tool_step(void) {
  hook("/hooks", "SessionStart", "m1", "mac-a", "\"permission_mode\":\"auto\"");
  snprintf(app.sessions[0].mode_next, sizeof(app.sessions[0].mode_next), "plan");
  uint32_t id = hook("/hooks", "PreToolUse", "m1", "mac-a", READ_IN ",\"permission_mode\":\"auto\"");
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"permissionDecision\":\"ask\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "plan mode"));
  id = hook("/hooks/decide", "PermissionRequest", "m1", "mac-a", READ_IN);
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));  // never parked: answered at once
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"setMode\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"plan\""));
  TEST_ASSERT_EQUAL_STRING("", app.sessions[0].mode_next);
  TEST_ASSERT_EQUAL_STRING("plan", app.sessions[0].mode);
  id = hook("/hooks", "PreToolUse", "m1", "mac-a", READ_IN ",\"permission_mode\":\"plan\"");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));  // done: no more asks
}

// The forced ask only ever lands on a read-only tool inside the project, in the main agent: anything else would
// be approved without you seeing it. Those wait for your YES (the old path).
static void test_mode_switch_never_auto_approves_anything_that_matters(void) {
  hook("/hooks", "SessionStart", "m1", "mac-a", "\"permission_mode\":\"default\"");
  snprintf(app.sessions[0].mode_next, sizeof(app.sessions[0].mode_next), "acceptEdits");
  const char* unsafe[] = {
      "\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"rm -rf build\"}",
      "\"tool_name\":\"Write\",\"tool_input\":{\"file_path\":\"/x/proj/a.txt\",\"content\":\"x\"}",
      "\"tool_name\":\"Read\",\"tool_input\":{\"file_path\":\"/etc/passwd\"}",
      "\"tool_name\":\"Read\",\"tool_input\":{\"file_path\":\"/x/proj/../../etc/passwd\"}",
      "\"tool_name\":\"Read\",\"tool_input\":{\"file_path\":\"/x/project2/a.txt\"}",
      "\"tool_name\":\"WebFetch\",\"tool_input\":{\"url\":\"https://example.com\"}",
      READ_IN ",\"agent_id\":\"sub1\"",  // a subagent's step
  };
  for (size_t i = 0; i < sizeof(unsafe) / sizeof(unsafe[0]); i++) {
    uint32_t id = hook("/hooks", "PreToolUse", "m1", "mac-a", unsafe[i]);
    TEST_ASSERT_EQUAL_STRING_MESSAGE("{}", body_of(id), unsafe[i]);
  }
  // a real prompt for Bash parks as always; YES carries the mode
  uint32_t id = hook("/hooks/decide", "PermissionRequest", "m1", "mac-a", unsafe[0]);
  TEST_ASSERT_NULL(reply_for(id));
  TEST_ASSERT_EQUAL_INT(1, app_pending_count(&app));
  press(BTN_CROSS, 0);
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"acceptEdits\""));
}

// Deep project folders (macOS temp dirs run past 100 bytes): still recognised as "inside"; one too long to keep
// whole is never guessed at.
static void test_mode_switch_with_a_long_working_directory(void) {
  char dir[300], extra[700];
  snprintf(dir, sizeof(dir), "/private/var/folders/zj/%0120d/proj", 0);  // ~150 bytes
  snprintf(extra, sizeof(extra), "\"cwd\":\"%s\",\"tool_name\":\"Read\",\"tool_input\":{\"file_path\":\"%s/a.txt\"}", dir, dir);
  hook("/hooks", "SessionStart", "m1", "mac-a", NULL);
  snprintf(app.sessions[0].mode_next, sizeof(app.sessions[0].mode_next), "plan");
  TEST_ASSERT_NOT_NULL(strstr(body_of(hook("/hooks", "PreToolUse", "m1", "mac-a", extra)), "\"ask\""));
  hook("/hooks/decide", "PermissionRequest", "m1", "mac-a", extra);
  TEST_ASSERT_EQUAL_STRING("plan", app.sessions[0].mode);

  snprintf(dir, sizeof(dir), "/x/%0270d", 0);  // longer than the hook keeps
  snprintf(extra, sizeof(extra), "\"cwd\":\"%s\",\"tool_name\":\"Read\",\"tool_input\":{\"file_path\":\"%s/a.txt\"}", dir, dir);
  hook("/hooks", "SessionStart", "m2", "mac-a", NULL);
  app.sessions[1].mode_next[0] = 0;
  snprintf(app.sessions[1].mode_next, sizeof(app.sessions[1].mode_next), "plan");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(hook("/hooks", "PreToolUse", "m2", "mac-a", extra)));
}

// A forced ask whose PermissionRequest comes late (or for another tool) is never answered blind.
static void test_mode_forced_ask_expires(void) {
  hook("/hooks", "SessionStart", "m1", "mac-a", NULL);
  snprintf(app.sessions[0].mode_next, sizeof(app.sessions[0].mode_next), "plan");
  hook("/hooks", "PreToolUse", "m1", "mac-a", READ_IN);
  uint32_t id = hook("/hooks/decide", "PermissionRequest", "m1", "mac-a",
                     "\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"ls\"}");
  TEST_ASSERT_NULL(reply_for(id));  // another tool: parked
  TEST_ASSERT_EQUAL_INT(1, app_pending_count(&app));
  press(BTN_TRIANGLE, 0);
  now += APP_MODE_ASK_MS + 1;
  id = hook("/hooks/decide", "PermissionRequest", "m1", "mac-a", READ_IN);
  TEST_ASSERT_NULL(reply_for(id));  // too late: parked
  TEST_ASSERT_EQUAL_STRING("plan", app.sessions[0].mode_next);
}

// SAY: a note for Claude, delivered once at the main agent's next tool step (additionalContext).
static void test_say_rides_on_the_next_tool_step_once(void) {
  hook("/hooks", "UserPromptSubmit", "s1", "mac-a", "\"prompt\":\"go\"");
  uint32_t id = request_trusted("POST", "/api/v1/say", "{\"session_id\":\"s1\",\"text\":\"Try a\\nsmaller step\"}");
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"delivered\":false"));
  TEST_ASSERT_EQUAL_STRING("Try a smaller step", app.sessions[0].say);  // one line
  id = hook("/hooks", "PostToolUse", "s1", "mac-a", "\"tool_name\":\"Bash\",\"agent_id\":\"sub1\"");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));  // a subagent's step doesn't take it
  id = hook("/hooks", "PostToolUse", "s1", "mac-a", "\"tool_name\":\"Bash\"");
  cJSON* r = parse(reply_for(id));
  cJSON* o = cJSON_GetObjectItem(r, "hookSpecificOutput");
  TEST_ASSERT_EQUAL_STRING("PostToolUse", cJSON_GetObjectItem(o, "hookEventName")->valuestring);
  TEST_ASSERT_NOT_NULL(strstr(cJSON_GetObjectItem(o, "additionalContext")->valuestring, "Try a smaller step"));
  cJSON_Delete(r);
  TEST_ASSERT_EQUAL_STRING("", app.sessions[0].say);
  id = hook("/hooks", "PreToolUse", "s1", "mac-a", "\"tool_name\":\"Bash\"");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));  // once
}

// SAY to a session that's done: it becomes the next prompt at once (the held DONE · NEXT? poll); queued earlier and
// never delivered (no tool step came): sent when the turn ends.
static void test_say_to_a_finished_session_wakes_it(void) {
  hook("/hooks", "UserPromptSubmit", "s1", "mac-a", "\"prompt\":\"go\"");
  hook("/hooks", "Stop", "s1", "mac-a", NULL);
  uint32_t poll = hook("/hooks/next", "Stop", "s1", "mac-a", NULL);
  TEST_ASSERT_NULL(reply_for(poll));  // held
  uint32_t id = request_trusted("POST", "/api/v1/say", "{\"session_id\":\"s1\",\"text\":\"run the tests\"}");
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"delivered\":true"));
  TEST_ASSERT_EQUAL_STRING("The user replied from the Tidbyt: run the tests", body_of(poll));
  TEST_ASSERT_EQUAL(SESS_THINKING, app.sessions[0].status);

  hook("/hooks", "UserPromptSubmit", "s2", "mac-a", "\"prompt\":\"go\"");
  request_trusted("POST", "/api/v1/say", "{\"session_id\":\"s2\",\"text\":\"explain\"}");
  hook("/hooks", "Stop", "s2", "mac-a", NULL);  // a text-only turn: no tool step carried it
  poll = hook("/hooks/next", "Stop", "s2", "mac-a", NULL);
  TEST_ASSERT_EQUAL_STRING("The user replied from the Tidbyt: explain", body_of(poll));
}

static void test_say_checks_its_input(void) {
  hook("/hooks", "UserPromptSubmit", "s1", "mac-a", "\"prompt\":\"go\"");
  TEST_ASSERT_EQUAL_INT(404, status_of(request_trusted("POST", "/api/v1/say", "{\"session_id\":\"nope\",\"text\":\"x\"}")));
  TEST_ASSERT_EQUAL_INT(400, status_of(request_trusted("POST", "/api/v1/say", "{\"session_id\":\"s1\"}")));
  TEST_ASSERT_EQUAL_INT(400, status_of(request_trusted("POST", "/api/v1/say", "not json")));
  char body[600], longtext[400];
  memset(longtext, 'a', sizeof(longtext) - 1);
  longtext[sizeof(longtext) - 1] = 0;
  snprintf(body, sizeof(body), "{\"session_id\":\"s1\",\"text\":\"%s\"}", longtext);
  request_trusted("POST", "/api/v1/say", body);
  TEST_ASSERT_EQUAL_INT(APP_SAY_MAX, (int)strlen(app.sessions[0].say));  // bounded
  request_trusted("POST", "/api/v1/say", "{\"session_id\":\"s1\",\"text\":\"\"}");
  TEST_ASSERT_EQUAL_STRING("", app.sessions[0].say);  // "" clears
  // never over the WiFi setup network
  TEST_ASSERT_EQUAL_INT(403, status_of(req_link("POST", "/api/v1/say", "{\"session_id\":\"s1\",\"text\":\"x\"}", true, false)));
}

// Picking the mode it's already in cancels a pending change; NO never carries it.
static void test_mode_pick_current_cancels_and_no_does_not_send_it(void) {
  post("/hooks", "session_start", "mac-a");
  snprintf(app.sessions[0].mode_next, sizeof(app.sessions[0].mode_next), "acceptEdits");
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_TRIANGLE, 0);  // NO
  TEST_ASSERT_NULL(strstr(body_of(id), "setMode"));
  TEST_ASSERT_EQUAL_STRING("acceptEdits", app.sessions[0].mode_next);  // still waiting for a YES
  open_session_menu();
  menu_select(MENU_SESSION_MODE, -1);
  press(BTN_CROSS, 0);
  app.menu_cursor = 0;  // DEFAULT = what it is now
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("", app.sessions[0].mode_next);
}

// NAME: PICK A NAME · TYPE A NAME · the repo · the branch · NO NAME. The quick picks set it and go back up.
static void test_name_level_quick_picks_set_and_clear_the_name(void) {
  post("/hooks", "session_start", "mac-a");
  open_session_menu();
  menu_select(MENU_SESSION_WORD, -1);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_WORD, app.menu_level);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_INT(4, n);  // PICK, TYPE, HDK - REPO (no branch known: the fixture's hook has none), NO NAME
  TEST_ASSERT_EQUAL_STRING("name:pick", menu_row_id(&items[0]));
  TEST_ASSERT_EQUAL_STRING("name:type", menu_row_id(&items[1]));
  TEST_ASSERT_EQUAL_STRING("name:repo", menu_row_id(&items[2]));
  TEST_ASSERT_EQUAL_STRING("name:none", menu_row_id(&items[3]));
  TEST_ASSERT_EQUAL_INT(0, app.menu_cursor);  // no name yet: the cursor starts on PICK A NAME
  render_golden("menu_name_level");
  app.menu_cursor = 2;  // the repo
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("HDK", app.sessions[0].focus);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_SESSION, app.menu_level);
  press(BTN_CROSS, 0);  // the cursor stayed on NAME
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_WORD, app.menu_level);
  n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_STRING("name:repo", menu_row_id(&items[app_menu_resolve(&app, items, n)]));  // opens on it
  app.menu_cursor = 3;  // NO NAME
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("", app.sessions[0].focus);
}

// The repo and the branch (sent by our hook command) are offered as names; picking one names the session
// and the list opens on it next time. A later hook without branch / title keeps them.
static void test_name_level_offers_the_repo_and_the_branch(void) {
  post_json("/hooks", "{\"session_id\":\"s-br\",\"hook_event_name\":\"SessionStart\",\"cwd\":\"/Users/me/Developer/hdk\","
                      "\"tidbyt_branch\":\"feat/session-tag\",\"tidbyt_title\":\"Tidbyt session tags\"}", "mac-a");
  TEST_ASSERT_EQUAL_STRING("feat/session-tag", app.sessions[0].branch);
  TEST_ASSERT_EQUAL_STRING("Tidbyt session tags", app.sessions[0].title);
  TEST_ASSERT_EQUAL_STRING("/Users/me/Developer/hdk", app.sessions[0].cwd);
  open_session_menu();
  menu_select(MENU_SESSION_WORD, -1);
  press(BTN_CROSS, 0);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_INT(5, n);  // PICK, TYPE, REPO, BRANCH, NO NAME
  TEST_ASSERT_EQUAL_STRING("name:branch", menu_row_id(&items[3]));
  app.menu_cursor = 3;
  render_golden("menu_name_picks");
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("FEAT/SESSION-TAG", app.sessions[0].focus);  // upper case, <= 16
  press(BTN_CROSS, 0);  // back into the list: it opens on BRANCH
  n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_INT(-2, items[app_menu_resolve(&app, items, n)].arg);
  post_json("/hooks", "{\"session_id\":\"s-br\",\"hook_event_name\":\"Stop\",\"cwd\":\"/Users/me/Developer/hdk\"}", "mac-a");
  TEST_ASSERT_EQUAL_STRING("feat/session-tag", app.sessions[0].branch);
  TEST_ASSERT_EQUAL_STRING("Tidbyt session tags", app.sessions[0].title);
}

// The suggested names: sorted, unique, A-Z only, short enough for the 2x pick view, ~300, and the old fixed words.
static void test_suggested_names_are_sorted_unique_and_short(void) {
  TEST_ASSERT_TRUE(NAME_SUGGESTION_COUNT >= 280 && NAME_SUGGESTION_COUNT <= 340);
  for (int i = 0; i < NAME_SUGGESTION_COUNT; i++) {
    const char* w = NAME_SUGGESTIONS[i];
    size_t len = strlen(w);
    TEST_ASSERT_TRUE_MESSAGE(len >= 2 && len <= NAME_SUGGESTION_MAX_LEN, w);
    for (const char* c = w; *c; c++) TEST_ASSERT_TRUE_MESSAGE(*c >= 'A' && *c <= 'Z', w);
    if (i) TEST_ASSERT_TRUE_MESSAGE(strcmp(NAME_SUGGESTIONS[i - 1], w) < 0, w);  // sorted + unique
  }
  const char* old[] = {"TESTS", "DOCS", "BUILD", "REVIEW", "FIX", "DEPLOY"};  // the old NICKNAME words live on here
  for (int k = 0; k < 6; k++) {
    bool found = false;
    for (int i = 0; i < NAME_SUGGESTION_COUNT; i++) found |= !strcmp(NAME_SUGGESTIONS[i], old[k]);
    TEST_ASSERT_TRUE_MESSAGE(found, old[k]);
  }
}

static int name_index(const char* w) {
  for (int i = 0; i < NAME_SUGGESTION_COUNT; i++)
    if (!strcmp(NAME_SUGGESTIONS[i], w)) return i;
  return -1;
}

static void open_name_picker(menu_kind_t which) {
  open_session_menu();
  menu_select(MENU_SESSION_WORD, -1);
  press(BTN_CROSS, 0);
  menu_select(which, 0);
  press(BTN_CROSS, 0);
}

// PICK A NAME: ↑/↓ one name (wraps), ←/→ and L1/R1 jump a letter (wraps), ✕ names the session, ○ cancels.
static void test_pick_a_name_browses_jumps_letters_and_picks(void) {
  post("/hooks", "session_start", "mac-a");
  open_name_picker(MENU_WORD_LIST);
  TEST_ASSERT_EQUAL(VIEW_NAME_LIST, app.view);
  TEST_ASSERT_EQUAL_INT(name_index("HARBOR"), app.name_edit.pick);  // no name: starts at the repo's letter (HDK → H)
  render_golden("name_list_h");
  press(BTN_UP, 0);
  TEST_ASSERT_EQUAL_STRING("GUSTO", NAME_SUGGESTIONS[app.name_edit.pick]);  // the one before
  press(BTN_R1, 0);
  TEST_ASSERT_EQUAL_INT(name_index("HARBOR"), app.name_edit.pick);  // next letter's first
  press(BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL_STRING("IGLOO", NAME_SUGGESTIONS[app.name_edit.pick]);
  press(BTN_LEFT, 0);
  press(BTN_L1, 0);
  TEST_ASSERT_EQUAL_STRING("GALE", NAME_SUGGESTIONS[app.name_edit.pick]);  // previous letter's first
  app.name_edit.pick = 0;
  press(BTN_UP, 0);
  TEST_ASSERT_EQUAL_INT(NAME_SUGGESTION_COUNT - 1, app.name_edit.pick);  // wraps to the end
  press(BTN_R1, 0);
  TEST_ASSERT_EQUAL_INT(0, app.name_edit.pick);  // and the letter jump wraps to A
  press(BTN_L1, 0);
  TEST_ASSERT_EQUAL_INT('Z', NAME_SUGGESTIONS[app.name_edit.pick][0]);  // A ← wraps to the first Z
  TEST_ASSERT_NOT_EQUAL('Z', NAME_SUGGESTIONS[app.name_edit.pick - 1][0]);
  press(BTN_CIRCLE, 0);  // cancel: back to the NAME level, nothing set
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_WORD, app.menu_level);
  TEST_ASSERT_EQUAL_STRING("", app.sessions[0].focus);
  press(BTN_CROSS, 0);  // PICK A NAME again (the cursor stayed on it)
  TEST_ASSERT_EQUAL(VIEW_NAME_LIST, app.view);
  app.name_edit.pick = (int16_t)name_index("NEBULA");
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("NEBULA", app.sessions[0].focus);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_SESSION, app.menu_level);  // saved: up to the session, like the other picks
  press(BTN_CROSS, 0);  // NAME again (the cursor stayed on it)
  menu_select(MENU_WORD_LIST, 0);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_INT(name_index("NEBULA"), app.name_edit.pick);  // reopens on the current name
  render_golden("name_list_current");
}

// TYPE A NAME: starts from the current name; ✕ types, □ deletes, OPTIONS or ✓ saves, ○ cancels; ≤ 16 characters.
static void test_type_a_name_types_deletes_saves_and_cancels(void) {
  post("/hooks", "session_start", "mac-a");
  app_set_focus(&app, "mac-a", app.sessions[0].id, "ab", 0);  // "AB"
  open_name_picker(MENU_WORD_TYPE);
  TEST_ASSERT_EQUAL(VIEW_NAME_KEYS, app.view);
  TEST_ASSERT_EQUAL_STRING("AB", app.name_edit.buf);
  render_golden("name_keys_hint");  // until the first press: how it works
  press(BTN_RIGHT, 0);  // B
  press(BTN_RIGHT, 0);  // C
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("ABC", app.name_edit.buf);
  press(BTN_SQUARE, 0);
  press(BTN_SQUARE, 0);
  TEST_ASSERT_EQUAL_STRING("A", app.name_edit.buf);
  press(BTN_UP, 0);  // wraps to the digits row
  press(BTN_CROSS, 0);  // 2 (column 2)
  TEST_ASSERT_EQUAL_STRING("A2", app.name_edit.buf);
  render_golden("name_keys_typing");
  press(BTN_CIRCLE, 0);  // cancel: nothing changes
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_WORD, app.menu_level);
  TEST_ASSERT_EQUAL_STRING("AB", app.sessions[0].focus);
  press(BTN_CROSS, 0);  // TYPE A NAME again (the cursor stayed on it)
  TEST_ASSERT_EQUAL(VIEW_NAME_KEYS, app.view);
  for (int i = 0; i < 20; i++) press(BTN_CROSS, 0);  // types up to the limit
  TEST_ASSERT_EQUAL_INT(APP_FOCUS_MAX, app.name_edit.len);
  for (int i = 0; i < 20; i++) press(BTN_SQUARE, 0);
  TEST_ASSERT_EQUAL_STRING("", app.name_edit.buf);
  press(BTN_CROSS, 0);  // A
  press(BTN_DOWN, 0);
  press(BTN_DOWN, 0);  // row 3: UVWXYZ .-✓, column 0 = U
  press(BTN_RIGHT, 0);
  press(BTN_RIGHT, 0);  // W
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("AW", app.name_edit.buf);
  press(BTN_OPTIONS, 0);  // save
  TEST_ASSERT_EQUAL_STRING("AW", app.sessions[0].focus);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_SESSION, app.menu_level);
  press(BTN_CROSS, 0);  // NAME again
  menu_select(MENU_WORD_TYPE, 0);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("AW", app.name_edit.buf);
  press(BTN_SQUARE, 0);
  press(BTN_SQUARE, 0);
  press(BTN_DOWN, 0);
  press(BTN_DOWN, 0);
  press(BTN_LEFT, 0);  // wraps to the last column: the ✓ key
  press(BTN_CROSS, 0);  // ✓ with nothing typed: back to automatic
  TEST_ASSERT_EQUAL_STRING("", app.sessions[0].focus);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_SESSION, app.menu_level);
}

// The session ends while you're naming it: nothing is saved, the menu goes HOME.
static void test_naming_a_session_that_ends_saves_nothing(void) {
  post("/hooks", "session_start", "mac-a");
  open_name_picker(MENU_WORD_LIST);
  TEST_ASSERT_EQUAL(VIEW_NAME_LIST, app.view);
  post("/hooks", "session_end", "mac-a");
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_INT(0, app_session_count(&app));  // not re-created by the save
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_HOME, app.menu_level);
}

// Home: REPO:BRANCH @ MACHINE - AI TITLE on the third row (ticker).
static void test_home_shows_repo_branch_and_ai_title(void) {
  post_json("/hooks", "{\"session_id\":\"s-br\",\"hook_event_name\":\"SessionStart\",\"cwd\":\"/Users/me/Developer/hdk\","
                      "\"tidbyt_branch\":\"main\",\"tidbyt_title\":\"Session tags\"}", "mac-a");
  app.view = VIEW_HOME;
  render_golden("claude_home_repo_branch_title");
}

// A session ending while you're in its submenu: the menu falls back to HOME, never a stale slot.
static void test_session_ending_under_its_submenu_falls_back_to_home(void) {
  post("/hooks", "session_start", "mac-a");
  open_session_menu();
  menu_select(MENU_SESSION_MODE, -1);
  press(BTN_CROSS, 0);
  post("/hooks", "session_end", "mac-a");
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_HOME, app.menu_level);
  TEST_ASSERT_EQUAL_INT(0, app.menu_depth);
  fb_t fb;
  app_render(&app, &fb, now);
  press(BTN_CROSS, 0);  // whatever is first on HOME now: never the gone session
  TEST_ASSERT_TRUE(app.view != VIEW_HOME || app.focus_session < 0);
}

// /api/v1/state says where you are: menu_row + menu_path.
static void test_state_reports_menu_path_and_row(void) {
  post("/hooks", "session_start", "mac-a");
  post("/hooks", "user_prompt_submit", "mac-a");
  open_session_menu();
  menu_select(MENU_SESSION_STOP, -1);
  uint32_t id = request_trusted("GET", "/api/v1/state", NULL);
  cJSON* r = parse(reply_for(id));
  TEST_ASSERT_EQUAL_STRING("stop", cJSON_GetObjectItem(r, "menu_row")->valuestring);
  cJSON* path = cJSON_GetObjectItem(r, "menu_path");
  TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(path));
  TEST_ASSERT_EQUAL_STRING("home", cJSON_GetArrayItem(path, 0)->valuestring);
  TEST_ASSERT_EQUAL_STRING("session:hdk", cJSON_GetArrayItem(path, 1)->valuestring);
  cJSON_Delete(r);
}

// The shell hands the controller state in through app_set_pad: the name only counts while connected.
static void test_set_pad_keeps_the_name_only_while_connected(void) {
  pad_state_t st = {.connected = true, .kind = PAD_KIND_SWITCH_PRO, .battery = 200};
  app_set_pad(&app, &st, "Pro Controller", 120);
  TEST_ASSERT_EQUAL_STRING("Pro Controller", app.pad_name);
  TEST_ASSERT_EQUAL(PAD_KIND_SWITCH_PRO, app_pad_kind(&app));
  TEST_ASSERT_EQUAL_UINT32(120, app.pad_hz);
  st.connected = false;
  app_set_pad(&app, &st, "Pro Controller", 0);
  TEST_ASSERT_EQUAL_STRING("", app.pad_name);
  TEST_ASSERT_EQUAL(PAD_KIND_SWITCH_PRO, app_pad_kind(&app));  // labels keep the last kind
}

static void test_controller_test_keeps_every_button_but_ps(void) {
  press(BTN_CREATE, 0);  // Create toggles it too
  TEST_ASSERT_EQUAL(VIEW_DIAG, app.view);
  static const button_t bs[] = {BTN_CROSS, BTN_CIRCLE, BTN_TRIANGLE, BTN_SQUARE, BTN_UP, BTN_L1, BTN_OPTIONS, BTN_MUTE};
  for (size_t i = 0; i < sizeof(bs) / sizeof(bs[0]); i++) {
    press(bs[i], 0);
    TEST_ASSERT_EQUAL(VIEW_DIAG, app.view);
  }
  press(BTN_CREATE, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

// Buttons with no meaning (OPTIONS, MUTE, L2, stick clicks) do nothing anywhere: no reply, no stop, no crash.
static void test_unused_buttons_do_nothing_anywhere(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  uint32_t q = post("/hooks/decide", "pre_tool_use_ask", "mac-b");
  static const button_t bs[] = {BTN_OPTIONS, BTN_MUTE, BTN_L2, BTN_R2, BTN_L3, BTN_R3};
  for (size_t i = 0; i < sizeof(bs) / sizeof(bs[0]); i++) press(bs[i], 0);
  press(BTN_R1, 0);  // the question
  for (size_t i = 0; i < sizeof(bs) / sizeof(bs[0]); i++) press(bs[i], 0);
  TEST_ASSERT_NULL(reply_for(id));
  TEST_ASSERT_NULL(reply_for(q));
  TEST_ASSERT_EQUAL_INT(2, app_pending_count(&app));
}

static void test_ps_backs_out_of_a_prompt_and_cross_reopens_it(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_NULL(reply_for(id));
  TEST_ASSERT_EQUAL_INT(1, app_pending_count(&app));
  press(BTN_CROSS, 0);  // the session (marked !) → its submenu, on OPEN
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  press(BTN_CROSS, 0);  // OPEN → its prompt
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  press(BTN_CROSS, 0);  // allow
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
}

static void test_circle_on_a_prompt_is_back_and_it_keeps_waiting(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_NULL(reply_for(id));
  TEST_ASSERT_EQUAL_INT(1, app_pending_count(&app));
  uint32_t q = post("/hooks/decide", "pre_tool_use_ask", "mac-b");
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_NULL(reply_for(q));
}

static void test_a_new_prompt_interrupts_the_menu_and_apps(void) {
  press(BTN_CREATE, 0);
  TEST_ASSERT_EQUAL(VIEW_DIAG, app.view);
  post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  post("/hooks/decide", "permission_request_bash", "mac-b");
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
}

static void test_cross_stop_screen_then_cross_stops_at_the_next_hook(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  post("/hooks", "pre_tool_use_bash", "mac-a");
  press(BTN_CROSS, 0);  // ✕ on a working session: just a tip, never a stop
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_EQUAL_STRING("PS = MENU", app.hint);
  press(BTN_PS, 0);
  render_golden("claude_menu_working");  // HOME: the working session is just a row; stopping is in its submenu
  press(BTN_CIRCLE, 0);
  open_session_menu();
  render_golden("claude_session_menu_working");  // OPEN · STOP CLAUDE · MODE
  press(BTN_CIRCLE, 0);  // ○ = up one level
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_INT(MENU_LEVEL_HOME, app.menu_level);
  press(BTN_CIRCLE, 0);  // ○ on HOME = back to where PS was pressed
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  open_stop();  // PS → HDK → STOP CLAUDE → STOP CLAUDE?
  TEST_ASSERT_EQUAL(VIEW_STOP, app.view);
  render_golden("claude_stop_confirm");
  press(BTN_CROSS, 0);  // confirm
  TEST_ASSERT_TRUE(app.sessions[0].stop_requested);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);  // stays on the session, shows STOPPING
  press(BTN_CROSS, 0);  // already stopping: no second STOP screen
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  uint32_t id = post("/hooks", "post_tool_use_bash", "mac-a");
  cJSON* r = parse(reply_for(id));
  TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(r, "continue")));
  TEST_ASSERT_NOT_NULL(cJSON_GetObjectItem(r, "stopReason"));
  cJSON_Delete(r);
  TEST_ASSERT_FALSE(app.sessions[0].stop_requested);
  TEST_ASSERT_EQUAL(SESS_IDLE, app.sessions[0].status);
  TEST_ASSERT_EQUAL(STOP_DONE, app.sessions[0].stop_outcome);
  id = post("/hooks", "pre_tool_use_bash", "mac-a");  // delivered once only
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
}

static void test_stop_on_pre_tool_use_also_denies_the_tool(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  open_stop();
  press(BTN_CROSS, 0);
  uint32_t id = post("/hooks", "pre_tool_use_bash", "mac-a");
  cJSON* r = parse(reply_for(id));
  TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(r, "continue")));
  TEST_ASSERT_EQUAL_STRING("deny", cJSON_GetObjectItem(cJSON_GetObjectItem(r, "hookSpecificOutput"), "permissionDecision")->valuestring);
  cJSON_Delete(r);
}

static void test_stop_on_a_permission_request_denies_with_interrupt(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  open_stop();  // PS menu → STOP → STOP CLAUDE?
  press(BTN_CROSS, 0);
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");  // answered at once, never shown
  TEST_ASSERT_EQUAL_STRING("deny", behavior(reply_for(id)));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"interrupt\":true"));
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
}

static void test_text_only_turn_finishes_before_the_stop_lands(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  open_stop();  // PS menu → STOP → STOP CLAUDE?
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

static void test_stop_screen_after_claude_finished_stops_nothing(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  open_stop();
  TEST_ASSERT_EQUAL(VIEW_STOP, app.view);
  post("/hooks", "stop", "mac-a");  // finished while the question was on screen
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_FALSE(app.sessions[0].stop_requested);
  uint32_t id = post("/hooks", "user_prompt_submit", "mac-a");  // the next turn is not stopped
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
  TEST_ASSERT_EQUAL(SESS_THINKING, app.sessions[0].status);
}

static void test_cross_with_nothing_to_do_shows_a_hint(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  post("/hooks", "stop", "mac-a");  // done
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_EQUAL_STRING("NOTHING TO ANSWER", app.hint);  // done, and no NEXT? poll (hooks without one)
  press(BTN_SQUARE, 0);  // □ arms nothing any more
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

// The hint sits over the footer for 2.5 s, then the tick clears it.
static bool hint_drawn(uint32_t t) {
  fb_t fb;
  app_render(&app, &fb, t);
  rgb_t c = fb_get(&fb, 63, 31);
  return c.r == 20 && c.g == 20 && c.b == 30;
}

static void test_hint_shows_for_a_moment_then_clears(void) {
  post("/hooks", "stop", "mac-a");
  press(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(hint_drawn(now + 100));
  TEST_ASSERT_FALSE(hint_drawn(now + 2600));
  app_on_tick(&app, now + 2600, &fx);
  TEST_ASSERT_EQUAL_STRING("", app.hint);
}

// Regression: the hint compared `now < hint_until`, so one set just before the 2^32 ms wrap never showed.
static void test_hint_shows_across_uptime_wraparound(void) {
  now = 0xFFFFFF00u;
  post("/hooks", "stop", "mac-a");
  press(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(hint_drawn(now + 100));
  TEST_ASSERT_TRUE(hint_drawn(now + 1000));  // wrapped
  TEST_ASSERT_FALSE(hint_drawn(now + 2600));
}

// ================================================================ DONE · NEXT? (Stop poll, asyncRewake)

static bool poll_held(int si) {
  for (int i = 0; i < APP_MAX_POLLS; i++)
    if (app.polls[i].used && app.polls[i].session == si) return true;
  return false;
}

static const char* text_of(uint32_t id) {  // a poll's text/plain answer ("" = nothing)
  fx_t* r = reply_for(id);
  TEST_ASSERT_NOT_NULL_MESSAGE(r, "no reply");
  TEST_ASSERT_EQUAL_STRING("text/plain", r->content_type);
  return r->body ? r->body : "";
}

// A finished turn, the way the hooks arrive: the Stop status hook + the asyncRewake poll.
static uint32_t finish_turn(const char* host) {
  post("/hooks", "stop", host);
  return post("/hooks/next", "stop", host);
}

static void test_stop_finishes_at_once_and_old_decide_stop_is_status_only(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  uint32_t id = post("/hooks/decide", "stop", "mac-a");  // hooks written before /hooks/next
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
  TEST_ASSERT_EQUAL(SESS_DONE, app.sessions[0].status);
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  id = post("/hooks", "stop", "mac-a");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));
}

static void test_every_finished_session_offers_next_and_a_reply_wakes_claude(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  uint32_t id = finish_turn("mac-a");
  TEST_ASSERT_NULL(reply_for(id));  // held, without arming anything
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);  // never jumps onto the screen by itself
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));  // not a "needs you" prompt
  press(BTN_CROSS, 0);  // ✕ on the session: DONE · NEXT?
  TEST_ASSERT_EQUAL(VIEW_NEXT, app.view);
  press(BTN_DOWN, 0);  // RUN THE TESTS
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("The user replied from the Tidbyt: Run the tests and fix anything that fails.", text_of(id));
  TEST_ASSERT_EQUAL(SESS_THINKING, app.sessions[0].status);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_FALSE(poll_held(0));
}

static void test_quick_replies_list_and_their_instructions(void) {
  const quick_reply_t* q;
  int n = app_quick_replies(&q);
  static const char* labels[] = {"KEEP GOING", "RUN THE TESTS", "COMMIT IT", "EXPLAIN", "THAT'S ALL"};
  TEST_ASSERT_EQUAL_INT(5, n);
  for (int i = 0; i < n; i++) {
    TEST_ASSERT_EQUAL_STRING(labels[i], q[i].label);
    TEST_ASSERT_TRUE(i == n - 1 ? q[i].instruction == NULL : q[i].instruction && q[i].instruction[0]);
  }
}

static void test_thats_all_and_triangle_answer_nothing(void) {
  uint32_t id = finish_turn("mac-a");
  press(BTN_CROSS, 0);
  press(BTN_UP, 0);  // wraps to THAT'S ALL
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("", text_of(id));
  TEST_ASSERT_EQUAL(SESS_DONE, app.sessions[0].status);
  id = finish_turn("mac-a");
  press(BTN_CROSS, 0);
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_EQUAL_STRING("", text_of(id));
  press(BTN_CROSS, 0);  // nothing left to answer
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_EQUAL_STRING("NOTHING TO ANSWER", app.hint);
}

static void test_circle_on_next_is_back_and_the_poll_stays(void) {
  uint32_t id = finish_turn("mac-a");
  press(BTN_CROSS, 0);
  for (int i = 0; i < 5; i++) press(BTN_DOWN, 0);  // 5 rows: back on KEEP GOING
  TEST_ASSERT_EQUAL_INT(0, app.polls[app.focus_poll].cursor);
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_NULL(reply_for(id));
  press(BTN_CROSS, 0);  // ✕ on Home reopens it
  TEST_ASSERT_EQUAL(VIEW_NEXT, app.view);
  press(BTN_CROSS, 0);  // KEEP GOING
  TEST_ASSERT_NOT_NULL(strstr(text_of(id), "Keep going."));
}

static void test_typing_in_the_terminal_or_a_newer_stop_releases_the_poll(void) {
  uint32_t id = finish_turn("mac-a");
  post("/hooks", "user_prompt_submit", "mac-a");  // you typed in the terminal
  TEST_ASSERT_EQUAL_STRING("", text_of(id));
  uint32_t a = finish_turn("mac-a");
  uint32_t b = post("/hooks/next", "stop", "mac-a");  // a newer Stop for the same session
  TEST_ASSERT_EQUAL_STRING("", text_of(a));
  TEST_ASSERT_NULL(reply_for(b));
  hook("/hooks", "PreToolUse", "abc12345-0000-4000-8000-000000000001", "mac-a",
       "\"tool_name\":\"Bash\",\"agent_id\":\"bg1\",\"agent_type\":\"Explore\"");  // a background subagent works
  TEST_ASSERT_NULL(reply_for(b));
  post("/hooks", "pre_tool_use_bash", "mac-a");  // the main agent works again (woken some other way)
  TEST_ASSERT_EQUAL_STRING("", text_of(b));
}

static void test_session_end_clear_and_hangup_release_polls(void) {
  uint32_t id = finish_turn("mac-a");
  post("/hooks", "session_end", "mac-a");
  TEST_ASSERT_EQUAL_STRING("", text_of(id));
  id = finish_turn("mac-a");
  request_trusted("POST", "/api/v1/reset", NULL);
  TEST_ASSERT_EQUAL_STRING("", text_of(id));
  id = finish_turn("mac-a");
  fx_free(&fx);
  app_on_request_closed(&app, id, now, &fx);  // the hook was killed (session closed): forget it, no reply
  TEST_ASSERT_NULL(reply_for(id));
  TEST_ASSERT_FALSE(poll_held(0));
}

static void test_poll_deadline_and_clock_wrap(void) {
  now = 0xFFFFF000u;
  uint32_t id = finish_turn("mac-a");
  now += APP_POLL_TIMEOUT_MS - 1;  // wrapped past 0
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_NULL(reply_for(id));
  now += 1;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL_STRING("", text_of(id));
}

static void test_polls_have_their_own_table_and_never_crowd_out_prompts(void) {
  char sid[16];
  uint32_t ids[APP_MAX_POLLS + 1];
  for (int i = 0; i <= APP_MAX_POLLS; i++) {
    snprintf(sid, sizeof(sid), "done%d", i);
    now++;
    hook("/hooks", "Stop", sid, "mac-a", NULL);
    ids[i] = hook("/hooks/next", "Stop", sid, "mac-a", NULL);
  }
  TEST_ASSERT_EQUAL_STRING("", text_of(ids[0]));  // over the cap: the oldest finished session gives way
  for (int i = 1; i <= APP_MAX_POLLS; i++) TEST_ASSERT_NULL(reply_for(ids[i]));
  for (int i = 0; i < APP_MAX_PENDING; i++) {  // every permission slot is still free
    snprintf(sid, sizeof(sid), "perm%d", i);
    uint32_t id = hook("/hooks/decide", "PermissionRequest", sid, "mac-b", PERM_EXTRA);
    TEST_ASSERT_NULL(reply_for(id));
    fx_free(&fx);
  }
  TEST_ASSERT_EQUAL_INT(APP_MAX_PENDING, app_pending_count(&app));
  uint32_t id = hook("/hooks/next", "PreToolUse", "x", "mac-a", "\"tool_name\":\"Bash\"");  // only Stop polls
  TEST_ASSERT_EQUAL_STRING("", text_of(id));
}

static void test_removing_a_computer_releases_its_polls(void) {
  client_t c = {.used = true, .name = "mac-a", .token = "0123456789abcdef0123456789abcdef", .seq = 1};
  pair_load(&app, &c, 1);
  uint32_t id = finish_turn("mac-a");
  uint32_t other = finish_turn("mac-b");
  for (int i = 0; i < APP_MAX_CLIENTS; i++)
    if (app.clients[i].used && !strcmp(app.clients[i].name, "mac-a")) pair_forget(&app, i, &fx);
  TEST_ASSERT_EQUAL_STRING("", text_of(id));
  TEST_ASSERT_NULL(reply_for(other));
}

static void test_a_prompt_still_comes_first_on_cross(void) {
  finish_turn("mac-a");
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-b");
  app.view = VIEW_HOME;
  app.focus_session = 0;
  press(BTN_CROSS, 0);  // a waiting permission always wins ✕
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
}

// ================================================================ focus word

static void test_focus_word_replaces_the_spinner_word(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  const char* sid = app.sessions[0].id;
  char body[160];
  snprintf(body, sizeof(body), "{\"session_id\":\"%s\",\"label\":\"  windows port  \"}", sid);
  uint32_t id = post_json("/api/v1/focus", body, "mac-b");  // matched by session id, whatever the host header
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_EQUAL_INT(1, app_session_count(&app));
  TEST_ASSERT_EQUAL_STRING("WINDOWS PORT", app.sessions[0].focus);  // upper-cased, trimmed
  snprintf(body, sizeof(body), "{\"session_id\":\"%s\",\"label\":\"a really long focus label\"}", sid);
  post_json("/api/v1/focus", body, "mac-a");
  TEST_ASSERT_EQUAL_INT(APP_FOCUS_MAX, (int)strlen(app.sessions[0].focus));
  snprintf(body, sizeof(body), "{\"session_id\":\"%s\",\"label\":\"\"}", sid);
  post_json("/api/v1/focus", body, "mac-a");
  TEST_ASSERT_EQUAL_STRING("", app.sessions[0].focus);
}

static void test_focus_word_keeps_only_printable_ascii(void) {
  int si = app_set_focus(&app, "mac-a", "s1", "t\x01" "e\tst\xc3\xa9s\n", now);  // control chars, é (UTF-8)
  TEST_ASSERT_TRUE(si >= 0);
  TEST_ASSERT_EQUAL_STRING("TESTS", app.sessions[si].focus);
  app_set_focus(&app, "mac-a", "s1", "    ", now);  // only spaces = clear
  TEST_ASSERT_EQUAL_STRING("", app.sessions[si].focus);
  TEST_ASSERT_EQUAL_INT(-1, app_set_focus(&app, "mac-a", "", "x", now));  // no session id: refused
  TEST_ASSERT_EQUAL_INT(1, app_session_count(&app));
}

static void test_focus_creates_an_unknown_session(void) {
  uint32_t id = post_json("/api/v1/focus", "{\"session_id\":\"abc-123\",\"label\":\"cli\"}", "mac-z");
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_EQUAL_STRING("CLI", app.sessions[0].focus);
  TEST_ASSERT_EQUAL_STRING("mac-z", app.sessions[0].host);
  post_json("/api/v1/focus", "{\"session_id\":\"abc-124\",\"label\":\"x\"}", NULL);
  TEST_ASSERT_EQUAL_STRING("local", app.sessions[1].host);  // no host header
}

// /api/v1/nickname is the new name ({"nickname"}; /api/v1/focus + "label" still work); the reply and /api/v1/state
// carry nickname + branch + title.
static void test_nickname_endpoint_and_state_show_nickname_branch_title(void) {
  post_json("/hooks", "{\"session_id\":\"s-t\",\"hook_event_name\":\"UserPromptSubmit\",\"cwd\":\"/u/me/hdk\","
                      "\"prompt\":\"go\",\"tidbyt_branch\":\"main\",\"tidbyt_title\":\"Fix the stutter\"}", "mac-a");
  uint32_t id = post_json("/api/v1/nickname", "{\"session_id\":\"s-t\",\"nickname\":\"stutter\"}", "mac-a");
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"nickname\":\"STUTTER\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"branch\":\"main\""));
  id = post_json("/api/v1/nickname", "{\"session_id\":\"s-t\",\"label\":\"old name\"}", "mac-a");
  TEST_ASSERT_EQUAL_STRING("OLD NAME", app.sessions[0].focus);
  TEST_ASSERT_EQUAL_INT(400, status_of(post_json("/api/v1/nickname", "{\"session_id\":\"s-t\"}", "mac-a")));
  char* st = api_state_json(&app);
  TEST_ASSERT_NOT_NULL(strstr(st, "\"nickname\":\"OLD NAME\""));
  TEST_ASSERT_NOT_NULL(strstr(st, "\"branch\":\"main\""));
  TEST_ASSERT_NOT_NULL(strstr(st, "\"title\":\"Fix the stutter\""));
  TEST_ASSERT_NOT_NULL(strstr(st, "\"cwd\":\"/u/me/hdk\""));
  TEST_ASSERT_NOT_NULL(strstr(st, "\"seen_s\":"));
  TEST_ASSERT_NOT_NULL(strstr(st, "\"name\":\"OLD NAME\""));
  free(st);
  // NAME is the user's word now: /api/v1/name {"name"} (the older endpoints and fields keep working, above)
  id = post_json("/api/v1/name", "{\"session_id\":\"s-t\",\"name\":\"nebula\"}", "mac-a");
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"name\":\"NEBULA\""));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"nickname\":\"NEBULA\""));
  TEST_ASSERT_EQUAL_STRING("NEBULA", app.sessions[0].focus);
  TEST_ASSERT_EQUAL_INT(400, status_of(post_json("/api/v1/name", "{\"session_id\":\"s-t\"}", "mac-a")));
}

// GET /api/v1/names: the suggested names for the web page, the same list as PICK A NAME. Open (not secret), but
// never on the WiFi setup network.
static void test_suggested_names_endpoint(void) {
  snprintf(app.token, sizeof(app.token), "dev");  // like the device on WiFi: still open without the token
  uint32_t id = send("GET", "/api/v1/names", NULL, NULL, NULL, false, false);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  const char* b = body_of(id);
  TEST_ASSERT_NOT_NULL(strstr(b, "\"names\":[\"ACORN\""));
  TEST_ASSERT_NOT_NULL(strstr(b, "\"NEBULA\""));
  int n = 0;
  for (const char* c = b; *c; c++) n += *c == ',';
  TEST_ASSERT_EQUAL_INT(NAME_SUGGESTION_COUNT - 1, n);
  TEST_ASSERT_EQUAL_INT(403, status_of(send("GET", "/api/v1/names", NULL, NULL, NULL, false, true)));
}

// ================================================================ quiet sessions ("NO NEWS")

static void test_quiet_session_shows_no_news(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  TEST_ASSERT_FALSE(app_session_quiet(&app.sessions[0], now + 60000));
  TEST_ASSERT_TRUE(app_session_quiet(&app.sessions[0], now + APP_QUIET_MS + 1));
  fb_t fb;
  app_render(&app, &fb, now + 5 * 60000);  // 5 minutes of silence
  golden_check(&fb, "claude_home_quiet");
  post("/hooks/decide", "permission_request_bash", "mac-a");  // waiting on you is not "quiet"
  TEST_ASSERT_FALSE(app_session_quiet(&app.sessions[0], now + 10 * 60000));
  post("/hooks", "session_start", "mac-b");  // idle / done sessions are never quiet
  TEST_ASSERT_FALSE(app_session_quiet(&app.sessions[1], now + 10 * 60000));
}

// Regression: quiet compared `now - updated > QUIET` unsigned, so a frame timed even 1 ms before the last hook
// read as 49 days of silence (the claude_home_focus / claude_home_waiting goldens showed "NO NEWS 1193H2M").
static void test_quiet_is_wrap_safe_and_not_fooled_by_an_earlier_now(void) {
  now = 0xFFFFF000u;
  post("/hooks", "user_prompt_submit", "mac-a");
  const session_t* s = &app.sessions[0];
  TEST_ASSERT_FALSE(app_session_quiet(s, now - 1));
  TEST_ASSERT_FALSE(app_session_quiet(s, now + 60000));                 // wrapped, 1 minute later
  TEST_ASSERT_TRUE(app_session_quiet(s, now + APP_QUIET_MS + 1));       // wrapped, past the limit
}

// The elapsed timer ("1M5S") counts across the 2^32 ms wrap (it used to show 0S for the rest of the turn).
static void render_turn(uint32_t t0, uint32_t dt, fb_t* fb) {
  app_init(&app, t0);
  now = t0;
  post("/hooks", "user_prompt_submit", "mac-a");
  app_render(&app, fb, t0 + dt);
}

static void test_elapsed_timer_counts_across_uptime_wraparound(void) {
  fb_t a, b;
  render_turn(1000, 65000, &a);
  render_turn(0xFFFFFF00u, 65000, &b);
  for (int y = 0; y < 7; y++)
    for (int x = 49; x < 64; x++) {  // the timer only ("1M5S", 15 px) (the spinner word, left of it, depends on t0)
      rgb_t pa = fb_get(&a, x, y), pb = fb_get(&b, x, y);
      TEST_ASSERT_TRUE_MESSAGE(pa.r == pb.r && pa.g == pb.g && pa.b == pb.b, "timer differs after wraparound");
    }
}

// ================================================================ lightbar + rumble

static bool rumbled(uint16_t ms) {
  for (int i = 0; i < fx.n; i++)
    if (fx.v[i].kind == FX_PAD && fx.v[i].rumble_ms == ms) return true;
  return false;
}

static void test_lightbar_follows_the_focused_session(void) {
  post("/hooks", "session_start", "mac-a");
  TEST_ASSERT_EQUAL_HEX32(0x1440ff, app.lightbar);  // idle: blue
  post("/hooks", "user_prompt_submit", "mac-a");
  TEST_ASSERT_EQUAL_HEX32(0xff8a00, app.lightbar);  // working: amber
  fx_free(&fx);
  post("/hooks", "pre_tool_use_bash", "mac-a");
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_PAD));  // same colour: not resent
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_EQUAL_HEX32(0xff00a0, app.lightbar);  // needs you: magenta + a short buzz
  TEST_ASSERT_TRUE(rumbled(120));
  press(BTN_CROSS, 0);
  TEST_ASSERT_NOT_NULL(reply_for(id));
  post("/hooks", "stop", "mac-a");
  TEST_ASSERT_EQUAL_HEX32(0x00c83c, app.lightbar);  // done: green
}

static void test_rumble_tells_allow_deny_and_stop_apart(void) {
  post("/hooks/decide", "permission_request_bash", "mac-a");
  fx_free(&fx);
  press(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(rumbled(60));  // allow: a tick
  post("/hooks/decide", "permission_request_bash", "mac-a");
  fx_free(&fx);
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_TRUE(rumbled(200));  // deny: longer
  post("/hooks", "user_prompt_submit", "mac-a");
  open_stop();
  fx_free(&fx);
  press(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(rumbled(250));  // stop confirmed
  fx_free(&fx);
  post("/hooks", "pre_tool_use_bash", "mac-a");
  TEST_ASSERT_TRUE(rumbled(450));  // it really stopped: strong buzz
}

// ================================================================ PAIR CONTROLLER

static bool search_set(bool on) {
  for (int i = 0; i < fx.n; i++)
    if (fx.v[i].kind == FX_BT_PAIR && fx.v[i].rumble_ms == (on ? 1 : 0)) return true;
  return false;
}

static void test_pair_app_searches_only_while_open(void) {
  open_app(MENU_APP_PAIR);
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  TEST_ASSERT_TRUE(search_set(true));
  render_golden("pair_searching");
  snprintf(app.pad_name, sizeof(app.pad_name), "Pro Controller");
  render_golden("pair_connected");
  press(BTN_TRIANGLE, 0);  // arm
  TEST_ASSERT_TRUE(app.forget_armed);
  render_golden("pair_forget_confirm");
  press(BTN_DOWN, 0);  // anything else cancels
  TEST_ASSERT_FALSE(app.forget_armed);
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_BT_FORGET));
  press(BTN_TRIANGLE, 0);
  press(BTN_TRIANGLE, 0);  // confirm
  TEST_ASSERT_EQUAL_INT(1, count_fx(FX_BT_FORGET));
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);  // stays: pair the controller again right away
  TEST_ASSERT_FALSE(search_set(false));
  fx_free(&fx);
  press(BTN_CIRCLE, 0);  // done: search off
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_TRUE(search_set(false));
}

static void test_circle_while_forget_is_armed_leaves_without_forgetting(void) {
  open_app(MENU_APP_PAIR);
  press(BTN_TRIANGLE, 0);
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_BT_FORGET));
  open_app(MENU_APP_PAIR);  // re-opening starts disarmed
  TEST_ASSERT_FALSE(app.forget_armed);
}

// Regression: only ○ turned the search off; leaving PAIR CONTROLLER by PS, Create, a prompt or a reset left the
// radio searching for controllers indefinitely (the shell clears "pair open" only on FX_BT_PAIR off).
static void test_leaving_pair_controller_any_way_turns_the_search_off(void) {
  open_app(MENU_APP_PAIR);
  fx_free(&fx);
  press(BTN_PS, 0);
  TEST_ASSERT_TRUE(search_set(false));

  open_app(MENU_APP_PAIR);
  fx_free(&fx);
  press(BTN_CREATE, 0);
  TEST_ASSERT_EQUAL(VIEW_DIAG, app.view);
  TEST_ASSERT_TRUE(search_set(false));

  open_app(MENU_APP_PAIR);
  fx_free(&fx);
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  TEST_ASSERT_TRUE(search_set(false));
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_NOT_NULL(reply_for(id));

  open_app(MENU_APP_PAIR);
  fx_free(&fx);
  request("POST", "/api/v1/reset", "", NULL);
  TEST_ASSERT_TRUE(search_set(false));

  open_app(MENU_APP_PAIR);
  fx_free(&fx);
  press(BTN_UP, 0);  // staying in the app: no change
  TEST_ASSERT_FALSE(search_set(false));
}

// ================================================================ power-on pairing window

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
  TEST_ASSERT_FALSE(app_boot_searching(&app, now + 100));
  app_on_tick(&app, now + 100, &fx);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  app.pad.connected = false;
  TEST_ASSERT_FALSE(app_boot_searching(&app, now + 200));  // the window closed for good
  app_boot_window(&app, now, 30000, false);  // paired before: normal screen, quiet search
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_TRUE(app_boot_searching(&app, now + 1000));
  app_on_tick(&app, now + 30001, &fx);
  TEST_ASSERT_FALSE(app_boot_searching(&app, now + 30001));
}

static void test_skipping_the_countdown_keeps_searching_until_time_is_up(void) {
  app_boot_window(&app, now, 30000, true);
  press(BTN_CROSS, 0);  // skip the countdown
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_TRUE(app_boot_searching(&app, now + 1000));  // quietly, like a paired unit
  app_on_tick(&app, now + 30001, &fx);
  TEST_ASSERT_FALSE(app_boot_searching(&app, now + 30001));
}

static void test_pairing_window_across_uptime_wraparound(void) {
  now = 0xFFFFFFFFu - 5000;
  app_boot_window(&app, now, 30000, true);
  TEST_ASSERT_TRUE(app_boot_searching(&app, now + 10000));  // wrapped
  app_on_tick(&app, now + 10000, &fx);
  TEST_ASSERT_EQUAL(VIEW_BOOT, app.view);
  app_on_tick(&app, now + 30001, &fx);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_FALSE(app_boot_searching(&app, now + 30001));
}

// ================================================================ SNAKE (in the app; the game itself: test_snake)

static void test_snake_from_the_menu_plays_pauses_and_crashes(void) {
  open_app(MENU_APP_SNAKE);
  TEST_ASSERT_EQUAL(VIEW_SNAKE, app.view);
  snake_t* g = &app.snake;
  TEST_ASSERT_EQUAL(SNAKE_READY, g->state);
  render_golden("snake_ready");
  g->fx = (uint8_t)(g->x[g->head] + 1);  // food right in front of the head
  g->fy = g->y[g->head];
  press(BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, g->state);
  fx_free(&fx);
  app_on_tick(&app, now, &fx);  // the app ticks the game: eating = tiny tick on the controller
  TEST_ASSERT_EQUAL_INT(1, g->score);
  TEST_ASSERT_TRUE(rumbled(30));
  for (int i = 0; i < 3; i++) app_on_tick(&app, now + 1000u * (i + 1), &fx);
  TEST_ASSERT_EQUAL_INT(5, g->len);  // +2 per bite
  render_golden("snake_playing");
  press(BTN_CIRCLE, 0);  // ○ → menu, and the game pauses
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL(SNAKE_PAUSED, g->state);
  open_app(MENU_APP_SNAKE);  // resumes paused, same game
  TEST_ASSERT_EQUAL(SNAKE_PAUSED, g->state);
  TEST_ASSERT_EQUAL_INT(1, g->score);
  press(BTN_CROSS, 0);  // unpause
  uint32_t t = now + 10000;
  snake_press(g, BTN_DOWN, t); snake_tick(g, t += 1000);  // a tight square turn into its own body
  snake_press(g, BTN_LEFT, t); snake_tick(g, t += 1000);
  snake_press(g, BTN_UP, t);
  fx_free(&fx);
  app_on_tick(&app, t += 1000, &fx);
  TEST_ASSERT_EQUAL(SNAKE_DEAD, g->state);
  TEST_ASSERT_TRUE(rumbled(300));  // crash: a thud
  TEST_ASSERT_EQUAL_INT(1, g->best);
  render_golden("snake_crashed");
  press(BTN_CIRCLE, 0);
  open_app(MENU_APP_SNAKE);  // after a crash the menu starts a new game, best kept
  TEST_ASSERT_EQUAL(SNAKE_READY, g->state);
  TEST_ASSERT_EQUAL_INT(0, g->score);
  TEST_ASSERT_EQUAL_INT(1, g->best);
}

static void test_snake_only_moves_while_on_screen(void) {
  open_app(MENU_APP_SNAKE);
  press(BTN_RIGHT, 0);
  int head = app.snake.head;
  post("/hooks/decide", "permission_request_bash", "mac-a");  // a prompt takes the screen
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  for (int i = 1; i <= 20; i++) app_on_tick(&app, now + 1000u * i, &fx);
  TEST_ASSERT_EQUAL_INT(head, app.snake.head);
  TEST_ASSERT_NOT_EQUAL(SNAKE_DEAD, app.snake.state);
}

static void test_options_pauses_and_resumes_snake(void) {
  open_app(MENU_APP_SNAKE);
  press(BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, app.snake.state);
  press(BTN_OPTIONS, 0);  // OPTIONS / START (+ on a Switch pad)
  TEST_ASSERT_EQUAL(SNAKE_PAUSED, app.snake.state);
  TEST_ASSERT_EQUAL(VIEW_SNAKE, app.view);  // stays on the game
  int head = app.snake.head;
  for (int i = 1; i <= 5; i++) app_on_tick(&app, now + 1000u * i, &fx);
  TEST_ASSERT_EQUAL_INT(head, app.snake.head);  // frozen
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, app.snake.state);
  press(BTN_OPTIONS, 0);
  press(BTN_CROSS, 0);  // ✕ still resumes too
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, app.snake.state);
  // a Switch Pro's + arrives as OPTIONS through the controller mapping
  app_on_pad_press(&app, PAD_KIND_SWITCH_PRO, BTN_OPTIONS, BTN_OPTIONS, now, &fx);
  TEST_ASSERT_EQUAL(SNAKE_PAUSED, app.snake.state);
}

static void test_game_pauses_when_a_prompt_takes_the_screen(void) {
  open_app(MENU_APP_SNAKE);
  press(BTN_RIGHT, 0);
  post("/hooks/decide", "permission_request_bash", "mac-a");
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(SNAKE_PAUSED, app.snake.state);  // the menu row will say PAUSED
  press(BTN_CIRCLE, 0);  // prompt → Home (it stays waiting)
  open_app(MENU_APP_LANDER);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(LANDER_PLAYING, app.lander.state);
  press(BTN_PS, 0);
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(LANDER_PAUSED, app.lander.state);
}

// ================================================================ LANDER (in the app; the game itself: test_lander)

static void test_lander_from_the_menu_flies_pauses_and_comes_back(void) {
  int row = menu_index(MENU_APP_LANDER);
  TEST_ASSERT_EQUAL_INT(menu_index(MENU_APP_SNAKE) + 1, row);  // right under SNAKE
  open_app(MENU_APP_LANDER);
  TEST_ASSERT_EQUAL(VIEW_LANDER, app.view);
  lander_t* g = &app.lander;
  TEST_ASSERT_EQUAL(LANDER_READY, g->state);
  TEST_ASSERT_EQUAL_INT(1, g->level);
  press(BTN_CROSS, 0);  // launch (and a burn)
  TEST_ASSERT_EQUAL(LANDER_PLAYING, g->state);
  fx_free(&fx);
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_TRUE(rumbled(25));  // the engine lit: a light tick
  TEST_ASSERT_TRUE(g->fuel < g->fuel_max);
  press(BTN_OPTIONS, 0);  // OPTIONS pauses in the game
  TEST_ASSERT_EQUAL(LANDER_PAUSED, g->state);
  TEST_ASSERT_EQUAL(VIEW_LANDER, app.view);
  int32_t y = g->y;
  for (int i = 1; i <= 5; i++) app_on_tick(&app, now + 100u * i, &fx);
  TEST_ASSERT_EQUAL_INT32(y, g->y);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL(LANDER_PLAYING, g->state);
  g->score = 150;
  press(BTN_CIRCLE, 0);  // ○ → the PS menu, and the game pauses
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL(LANDER_PAUSED, g->state);
  app.menu_cursor = row;
  render_golden("menu_lander_paused");  // LANDER (PAUSED 150)
  uint8_t ground[LANDER_W];
  memcpy(ground, g->ground, sizeof(ground));
  open_app(MENU_APP_LANDER);  // the same flight, still paused
  TEST_ASSERT_EQUAL(LANDER_PAUSED, g->state);
  TEST_ASSERT_EQUAL_MEMORY(ground, g->ground, sizeof(ground));
  TEST_ASSERT_EQUAL_INT(150, g->score);
}

static void test_lander_crash_rumbles_and_game_over_restarts_from_the_menu(void) {
  open_app(MENU_APP_LANDER);
  lander_t* g = &app.lander;
  for (int ship = 0; ship < LANDER_SHIPS; ship++) {
    press(BTN_CROSS, 0);
    TEST_ASSERT_EQUAL(LANDER_PLAYING, g->state);
    g->thrust_until = now;
    g->vy = 40 * 1638;  // way too fast: straight down
    fx_free(&fx);
    uint32_t t = now;
    while (g->state == LANDER_PLAYING && t < now + 10000) app_on_tick(&app, t += 25, &fx);
    TEST_ASSERT_EQUAL(LANDER_CRASHED, g->state);
    TEST_ASSERT_TRUE(rumbled(350));
    now = t + LANDER_GUARD_MS;
    if (ship < LANDER_SHIPS - 1) press(BTN_CROSS, 0);  // retry
  }
  TEST_ASSERT_EQUAL_INT(0, g->ships);
  press(BTN_CIRCLE, 0);
  open_app(MENU_APP_LANDER);  // after game over the menu starts a new game
  TEST_ASSERT_EQUAL(LANDER_READY, g->state);
  TEST_ASSERT_EQUAL_INT(LANDER_SHIPS, g->ships);
}

static void test_lander_holds_thrust_from_the_real_controller(void) {
  open_app(MENU_APP_LANDER);
  lander_t* g = &app.lander;
  app.pad.connected = true;
  app.pad.kind = PAD_KIND_SWITCH_PRO;  // A (right face button) confirms on a Switch pad
  app_on_pad_press(&app, PAD_KIND_SWITCH_PRO, BTN_CIRCLE, BTN_CIRCLE, now, &fx);  // A = launch
  TEST_ASSERT_EQUAL(LANDER_PLAYING, g->state);
  app.pad.buttons = BTN_CIRCLE;  // …and keeps holding it
  int fuel = g->fuel;
  for (int i = 0; i <= 20; i++) app_on_tick(&app, now + 25u * i, &fx);  // 0.5 s: well past the press pulse
  TEST_ASSERT_EQUAL_INT(fuel - 21, g->fuel);
  app.pad.buttons = 0;  // let go
  app_on_tick(&app, now + 25u * 21, &fx);
  app_on_tick(&app, now + 25u * 22, &fx);
  TEST_ASSERT_EQUAL_INT(fuel - 21, g->fuel);
  TEST_ASSERT_FALSE(g->thrusting);
  app.pad.lx = PAD_AXIS_MAX - 1;  // the left stick rotates
  app_on_tick(&app, now + 25u * 23, &fx);
  TEST_ASSERT_EQUAL_INT(1, g->angle);
}

static void test_lander_shows_the_bang_when_a_prompt_waits(void) {
  post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_CIRCLE, 0);  // back: the prompt keeps waiting
  open_app(MENU_APP_LANDER);
  fb_t fb;
  app_render(&app, &fb, 300);  // blink phase on
  rgb_t c = fb_get(&fb, 61, 1);
  TEST_ASSERT_TRUE(c.r == 255 && c.g == 60 && c.b == 200);
}

// ================================================================ ABOUT (which Tidbyt, what it runs)

static void about_unit(void) {  // a unit with everything known, like the device fills it
  app_set_unit(&app, "2374");
  TEST_ASSERT_TRUE(app_set_tidbyt_name(&app, "desk"));
  device_info_t d = {.known = true, .mac = "24:4C:AB:E2:23:74", .heap_internal = 66263, .heap_min_internal = 62079,
                     .heap_psram = 4111672, .stack_free = 6208, .frames = 9970, .frames_late = 30,
                     .flash_size = 8u << 20, .app_size = 1677721, .app_slot = 4u << 20};
  app_set_device_info(&app, &d);
  app.display_order = 4;  // brg
  app.pad.kind = PAD_KIND_DUALSENSE;
  app.pad.connected = true;
  app.pad.battery = 190;
  snprintf(app.pad_name, sizeof(app.pad_name), "DualSense Wireless Controller");
  app.pad_hz = 51;
  app_set_network(&app, "up", "192.168.4.96", "claude-tidbyt-2374.local");
}

static void about_golden(const char* name) {
  fb_t f;
  app_render(&app, &f, now);  // the uptime line follows the clock
  golden_check(&f, name);
}

static void test_about_pages_through_this_unit_and_back_to_the_menu(void) {
  about_unit();
  now = 1000 + 3723000;  // up 01:02:03
  open_app(MENU_APP_ABOUT);
  TEST_ASSERT_EQUAL(VIEW_ABOUT, app.view);
  TEST_ASSERT_EQUAL_INT(0, app.about_page);
  about_golden("about_unit");  // TIDBYT 2374 · NAME DESK · UP 01:02:03
  static const char* const G[] = {"about_firmware", "about_network", "about_memory", "about_display",
                                  "about_controller", "about_storage", "about_claude"};
  for (int i = 0; i < 7; i++) {
    press(BTN_DOWN, 0);
    TEST_ASSERT_EQUAL_INT(i + 1, app.about_page);
    about_golden(G[i]);
  }
  press(BTN_DOWN, 0);  // the last page stays
  TEST_ASSERT_EQUAL_INT(7, app.about_page);
  press(BTN_CROSS, 0);  // ✕ wraps to the start
  TEST_ASSERT_EQUAL_INT(0, app.about_page);
  press(BTN_UP, 0);  // the first page stays
  TEST_ASSERT_EQUAL_INT(0, app.about_page);
  press(BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL_INT(1, app.about_page);
  press(BTN_LEFT, 0);
  TEST_ASSERT_EQUAL_INT(0, app.about_page);
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
}

static void test_about_without_device_facts_shows_dashes(void) {
  open_app(MENU_APP_ABOUT);  // unit tests / a shell that never filled them
  press(BTN_DOWN, 0);
  press(BTN_DOWN, 0);
  press(BTN_DOWN, 0);
  about_golden("about_memory_unknown");
  press(BTN_DOWN, 0);
  press(BTN_DOWN, 0);
  about_golden("about_controller_none");  // DUALSENSE (the default) · NOT CONNECTED
}

static void test_tidbyt_name_rules(void) {
  app_set_unit(&app, "2374");
  char label[48];
  app_unit_label(&app, label, sizeof(label));
  TEST_ASSERT_EQUAL_STRING("TIDBYT 2374", label);
  TEST_ASSERT_TRUE(app_set_tidbyt_name(&app, "  desk 2. "));
  TEST_ASSERT_EQUAL_STRING("DESK 2.", app.tidbyt_name);  // upper-cased, trimmed
  app_unit_label(&app, label, sizeof(label));
  TEST_ASSERT_EQUAL_STRING("DESK 2. (TIDBYT 2374)", label);
  TEST_ASSERT_FALSE(app_set_tidbyt_name(&app, "THIRTEEN CHRS"));  // 13: too long
  TEST_ASSERT_FALSE(app_set_tidbyt_name(&app, "a\"b"));           // quotes never reach JSON or the screen
  TEST_ASSERT_FALSE(app_set_tidbyt_name(&app, "caf\xc3\xa9"));    // no UTF-8: the font has none
  TEST_ASSERT_EQUAL_STRING("DESK 2.", app.tidbyt_name);          // refused: unchanged
  TEST_ASSERT_TRUE(app_set_tidbyt_name(&app, "TWELVE CHARS"));
  TEST_ASSERT_TRUE(app_set_tidbyt_name(&app, ""));
  TEST_ASSERT_EQUAL_STRING("", app.tidbyt_name);
}

// ================================================================ DUSTRUN (in the app; the game itself: test_dustrun)

static void test_dustrun_from_the_menu_races_pauses_and_comes_back(void) {
  int row = menu_index(MENU_APP_DUSTRUN);
  TEST_ASSERT_EQUAL_INT(menu_index(MENU_APP_LANDER) + 1, row);  // with the other games…
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL(MENU_APP_ABOUT, items[n - 1].kind);  // …and ABOUT stays last
  open_app(MENU_APP_DUSTRUN);
  TEST_ASSERT_EQUAL(VIEW_DUSTRUN, app.view);
  dustrun_t* g = &app.dustrun;
  TEST_ASSERT_EQUAL(DUSTRUN_TITLE, g->state);
  press(BTN_CROSS, 0);  // the lights
  TEST_ASSERT_EQUAL(DUSTRUN_COUNTDOWN, g->state);
  fx_free(&fx);
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_TRUE(rumbled(30));  // the first red light: a tick
  uint32_t t = now;
  while (g->state == DUSTRUN_COUNTDOWN) app_on_tick(&app, t += 25, &fx);
  TEST_ASSERT_EQUAL(DUSTRUN_RACING, g->state);
  now = t;
  press(BTN_OPTIONS, 0);  // OPTIONS pauses in the game
  TEST_ASSERT_EQUAL(DUSTRUN_PAUSED, g->state);
  TEST_ASSERT_EQUAL(VIEW_DUSTRUN, app.view);
  int32_t left = g->time_left;
  for (int i = 1; i <= 5; i++) app_on_tick(&app, now + 100u * i, &fx);
  TEST_ASSERT_EQUAL_INT32(left, g->time_left);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL(DUSTRUN_RACING, g->state);
  g->lap = 2;
  press(BTN_CIRCLE, 0);  // ○ → the PS menu, and the race pauses
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL(DUSTRUN_PAUSED, g->state);
  app.menu_cursor = row;
  render_golden("menu_dustrun_paused");  // DUSTRUN (PAUSED L2)
  open_app(MENU_APP_DUSTRUN);  // the same race, still paused; ✕ goes on
  TEST_ASSERT_EQUAL(DUSTRUN_PAUSED, g->state);
  TEST_ASSERT_EQUAL_INT(2, g->lap);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(DUSTRUN_RACING, g->state);
}

static void test_dustrun_pauses_when_a_prompt_or_ps_takes_the_screen(void) {
  open_app(MENU_APP_DUSTRUN);
  press(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(dustrun_running(&app.dustrun));
  post("/hooks/decide", "permission_request_bash", "mac-a");
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(DUSTRUN_PAUSED, app.dustrun.state);  // the lights froze too
  press(BTN_CIRCLE, 0);  // prompt → Home (it stays waiting)
  open_app(MENU_APP_DUSTRUN);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_TRUE(dustrun_running(&app.dustrun));
  press(BTN_PS, 0);
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(DUSTRUN_PAUSED, app.dustrun.state);
}

static void race_on(void) {
  open_app(MENU_APP_DUSTRUN);
  press(BTN_CROSS, 0);
  uint32_t t = now;
  while (app.dustrun.state == DUSTRUN_COUNTDOWN) app_on_tick(&app, t += 25, &fx);
  now = t;
}

static void test_dustrun_drives_from_the_held_controller_and_rumbles_on_a_hit(void) {
  race_on();
  dustrun_t* g = &app.dustrun;
  app.pad.connected = true;
  app.pad.kind = PAD_KIND_SWITCH_PRO;  // A (right face button) is the throttle on a Switch pad
  app.pad.buttons = BTN_CIRCLE;
  for (int i = 1; i <= 40; i++) app_on_tick(&app, now + 25u * i, &fx);  // 1 s: well past any press pulse
  TEST_ASSERT_TRUE(g->speed > DUSTRUN_VMAX / 3);
  int32_t s = g->speed;
  app.pad.buttons = 0;
  app.pad.r2 = PAD_TRIGGER_MAX;  // the analog trigger alone drives too
  app_on_tick(&app, now + 25u * 41, &fx);
  TEST_ASSERT_TRUE(g->speed > s);
  app.pad.r2 = 0;
  app.pad.lx = PAD_AXIS_MAX - 1;  // the left stick steers
  int32_t x = g->x;
  app_on_tick(&app, now + 25u * 42, &fx);
  TEST_ASSERT_TRUE(g->x > x);
  app.pad.lx = 0;
  g->cars[0].pos = g->pos + 60;  // a car right in front
  g->cars[0].x = (int16_t)g->x;
  g->cars[0].speed = 1000;
  fx_free(&fx);
  app_on_tick(&app, now + 25u * 43, &fx);
  TEST_ASSERT_TRUE(rumbled(300));  // a thud
  app.pad.connected = false;
}

static void test_dustrun_time_up_rumbles_and_the_menu_starts_a_new_race(void) {
  race_on();
  dustrun_t* g = &app.dustrun;
  g->time_left = 2;
  fx_free(&fx);
  app_on_tick(&app, now + 25, &fx);
  app_on_tick(&app, now + 50, &fx);
  TEST_ASSERT_EQUAL(DUSTRUN_TIMEUP, g->state);
  TEST_ASSERT_TRUE(rumbled(450));
  press(BTN_CIRCLE, 0);
  open_app(MENU_APP_DUSTRUN);  // after game over the menu starts a new race
  TEST_ASSERT_EQUAL(DUSTRUN_TITLE, g->state);
  TEST_ASSERT_EQUAL_INT32(DUSTRUN_START_S * 40, g->time_left);
}

static void test_dustrun_shows_the_bang_when_a_prompt_waits_and_switch_labels(void) {
  post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_CIRCLE, 0);  // back: the prompt keeps waiting
  open_app(MENU_APP_DUSTRUN);
  fb_t fb;
  app_render(&app, &fb, 300);  // blink phase on
  rgb_t c = fb_get(&fb, 61, 1);
  TEST_ASSERT_TRUE(c.r == 255 && c.g == 60 && c.b == 200);
  app.pad.kind = PAD_KIND_SWITCH_PRO;  // the title's button follows the controller: A
  render_golden("dustrun_app_title_switch");
}

// ================================================================ PRISM (in the app; the game itself: test_prism)

static void test_prism_from_the_menu_plays_pauses_and_comes_back(void) {
  int row = menu_index(MENU_APP_PRISM);
  TEST_ASSERT_EQUAL_INT(menu_index(MENU_APP_DUSTRUN) + 1, row);  // with the other games
  open_app(MENU_APP_PRISM);
  TEST_ASSERT_EQUAL(VIEW_PRISM, app.view);
  prism_t* g = &app.prism;
  TEST_ASSERT_EQUAL(PRISM_TITLE, g->state);
  render_golden("prism_app_title");
  press(BTN_CROSS, 0);  // start
  TEST_ASSERT_EQUAL(PRISM_PLAYING, g->state);
  fx_free(&fx);
  uint32_t t = now;
  app_on_tick(&app, t += 25, &fx);
  TEST_ASSERT_TRUE(rumbled(80));  // the start: a tick
  for (int i = 0; i < 4; i++) app_on_tick(&app, t += 25, &fx);
  now = t;
  TEST_ASSERT_TRUE(g->scroll_q > 0);
  press(BTN_OPTIONS, 0);  // OPTIONS pauses in the game
  TEST_ASSERT_EQUAL(PRISM_PAUSED, g->state);
  uint32_t q = g->scroll_q;
  for (int i = 1; i <= 5; i++) app_on_tick(&app, now + 100u * i, &fx);
  TEST_ASSERT_EQUAL_UINT32(q, g->scroll_q);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL(PRISM_PLAYING, g->state);
  g->score = 42;
  press(BTN_CIRCLE, 0);  // ○ → the PS menu, and the run pauses
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL(PRISM_PAUSED, g->state);
  app.menu_cursor = row;
  render_golden("menu_prism_paused");  // PRISM (PAUSED 42)
  open_app(MENU_APP_PRISM);  // the same run, still paused; OPTIONS goes on
  TEST_ASSERT_EQUAL(PRISM_PAUSED, g->state);
  TEST_ASSERT_EQUAL_INT(42, g->score);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL(PRISM_PLAYING, g->state);
}

// ================================================================ DIGDASH (in the app; the game itself: test_digdash)

static void test_digdash_from_the_menu_plays_pauses_and_comes_back(void) {
  int row = menu_index(MENU_APP_DIGDASH);
  TEST_ASSERT_EQUAL_INT(menu_index(MENU_APP_PRISM) + 1, row);  // with the other games
  open_app(MENU_APP_DIGDASH);
  TEST_ASSERT_EQUAL(VIEW_DIGDASH, app.view);
  digdash_t* g = &app.digdash;
  TEST_ASSERT_EQUAL(DIGDASH_TITLE, g->state);
  render_golden("digdash_app_title");
  press(BTN_CROSS, 0);  // start
  TEST_ASSERT_EQUAL(DIGDASH_PLAYING, g->state);
  fx_free(&fx);
  uint32_t t = now;
  app_on_tick(&app, t += 25, &fx);
  TEST_ASSERT_TRUE(rumbled(80));  // the start: a tick
  int32_t x0 = g->x;
  now = t;
  press(BTN_RIGHT, 0);  // walk (a press with no release: a short pulse)
  for (int i = 0; i < 4; i++) app_on_tick(&app, t += 25, &fx);
  now = t;
  TEST_ASSERT_TRUE(g->x > x0);
  press(BTN_OPTIONS, 0);  // OPTIONS pauses in the game
  TEST_ASSERT_EQUAL(DIGDASH_PAUSED, g->state);
  int32_t x = g->x;
  for (int i = 1; i <= 5; i++) app_on_tick(&app, now + 100u * i, &fx);
  TEST_ASSERT_EQUAL_INT32(x, g->x);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL(DIGDASH_PLAYING, g->state);
  g->score = 42;
  press(BTN_CIRCLE, 0);  // ○ is the shovel swipe in here: it stays in the game
  TEST_ASSERT_EQUAL(VIEW_DIGDASH, app.view);
  TEST_ASSERT_EQUAL(DIGDASH_PLAYING, g->state);
  TEST_ASSERT_TRUE(g->swipe > 0);
  press(BTN_PS, 0);  // only PS / Home leaves, and the run pauses
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL(DIGDASH_PAUSED, g->state);
  app.menu_cursor = row;
  render_golden("menu_digdash_paused");  // DIGDASH (PAUSED 42)
  open_app(MENU_APP_DIGDASH);  // the same run, still paused
  TEST_ASSERT_EQUAL(DIGDASH_PAUSED, g->state);
  TEST_ASSERT_EQUAL_INT(42, g->score);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL(DIGDASH_PLAYING, g->state);
}

// HOCKEY: player 1 = the main controller, player 2 = the second one (press2) or the computer. Player 2 only ever
// reaches a two-player game: on the menu, a prompt or another app its presses do nothing.
static void pad2_press(button_t raw) { app_on_pad2_press(&app, PAD_KIND_DUALSENSE, (uint32_t)raw, (uint32_t)raw, now, &fx); }

static void test_puck_duel_two_players_and_player2_reaches_only_the_game(void) {
  int row = menu_index(MENU_APP_PUCK);
  TEST_ASSERT_EQUAL_INT(menu_index(MENU_APP_DIGDASH) + 1, row);
  pad_state_t p2 = {.connected = true, .kind = PAD_KIND_DUALSENSE, .battery = 80};
  app_set_pad2(&app, &p2, "DualSense 2");
  TEST_ASSERT_TRUE(app_has_player2(&app));
  // on the PS menu, player 2's ✕ / ↓ do nothing
  press(BTN_PS, 0);
  int cur = app.menu_cursor;
  pad2_press(BTN_DOWN);
  pad2_press(BTN_CROSS);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_INT(cur, app.menu_cursor);
  open_app(MENU_APP_PUCK);
  TEST_ASSERT_EQUAL(VIEW_PUCK, app.view);
  puck_t* g = &app.puck;
  TEST_ASSERT_FALSE(g->cpu);  // a second controller: a person plays blue
  TEST_ASSERT_TRUE(count_fx(FX_PAD2) >= 1);  // player 2's controller lights blue
  pad2_press(BTN_CROSS);  // either player starts
  TEST_ASSERT_EQUAL(PUCK_PLAYING, g->state);
  // player 2 holds ↑ on its controller: the blue paddle moves, the red one doesn't
  p2.buttons = BTN_UP;
  app_set_pad2(&app, &p2, "DualSense 2");
  int32_t y1 = g->pad[0].y, y2 = g->pad[1].y;
  for (int i = 1; i <= 4; i++) app_on_tick(&app, now + 25u * i, &fx);
  now += 100;
  TEST_ASSERT_EQUAL_INT32(y1, g->pad[0].y);
  TEST_ASSERT_TRUE(g->pad[1].y < y2);
  pad2_press(BTN_OPTIONS);  // either pauses
  TEST_ASSERT_EQUAL(PUCK_PAUSED, g->state);
  pad2_press(BTN_PS);  // player 2's PS doesn't open the menu
  TEST_ASSERT_EQUAL(VIEW_PUCK, app.view);
  press(BTN_PS, 0);  // player 1's does; the match stays paused
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  // a Claude prompt: player 2 can't answer it
  post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  pad2_press(BTN_CROSS);
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  TEST_ASSERT_EQUAL_INT(1, app_pending_count(&app));
  // the second controller leaves: blue is the computer again
  p2.connected = false;
  app_set_pad2(&app, &p2, "");
  press(BTN_CIRCLE, 0);
  open_app(MENU_APP_PUCK);
  TEST_ASSERT_TRUE(g->cpu);
  app.menu_cursor = row;
}

static void test_digdash_pauses_when_a_prompt_or_ps_takes_the_screen(void) {
  open_app(MENU_APP_DIGDASH);
  press(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(digdash_running(&app.digdash));
  post("/hooks/decide", "permission_request_bash", "mac-a");
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(DIGDASH_PAUSED, app.digdash.state);
  press(BTN_CIRCLE, 0);  // prompt → Home (it stays waiting)
  open_app(MENU_APP_DIGDASH);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_TRUE(digdash_running(&app.digdash));
  press(BTN_PS, 0);
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(DIGDASH_PAUSED, app.digdash.state);
}

static void test_prism_pauses_when_a_prompt_or_ps_takes_the_screen(void) {
  open_app(MENU_APP_PRISM);
  press(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(prism_running(&app.prism));
  post("/hooks/decide", "permission_request_bash", "mac-a");
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(PRISM_PAUSED, app.prism.state);
  press(BTN_CIRCLE, 0);  // prompt → Home (it stays waiting)
  open_app(MENU_APP_PRISM);
  press(BTN_OPTIONS, 0);
  TEST_ASSERT_TRUE(prism_running(&app.prism));
  press(BTN_PS, 0);
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(PRISM_PAUSED, app.prism.state);
}

static void test_prism_fires_on_the_held_switch_a_and_buzzes_at_game_over(void) {
  open_app(MENU_APP_PRISM);
  press(BTN_CROSS, 0);
  prism_t* g = &app.prism;
  app.pad.connected = true;
  app.pad.kind = PAD_KIND_SWITCH_PRO;  // A (right face button) is confirm on a Switch pad
  app.pad.buttons = BTN_CIRCLE | BTN_UP;
  uint32_t t = now;
  int y0 = (int)g->y;
  for (int i = 0; i < 8; i++) app_on_tick(&app, t += 25, &fx);
  int shots = 0;
  for (int i = 0; i < PRISM_SHOTS; i++) shots += g->shots[i].used;
  TEST_ASSERT_TRUE(shots > 0);  // firing while A is held
  TEST_ASSERT_TRUE((int)g->y < y0);  // and moving up with the d-pad
  app.pad.buttons = 0;
  app.pad.ly = 400;  // the stick moves too (down)
  int y1 = (int)g->y;
  for (int i = 0; i < 4; i++) app_on_tick(&app, t += 25, &fx);
  TEST_ASSERT_TRUE((int)g->y > y1);
  app.pad.ly = 0;
  // the last life: an enemy bullet right on the ship
  g->lives = 1;
  g->invuln_until = 0;
  g->hot[0] = (prism_bullet_t){.x = g->x + 2 * 256, .y = g->y + 256, .used = true};
  fx_free(&fx);
  bool buzz = false;
  for (int i = 0; i < 3 && g->state == PRISM_PLAYING; i++) {
    app_on_tick(&app, t += 25, &fx);
    buzz = buzz || rumbled(600);
  }
  TEST_ASSERT_EQUAL(PRISM_OVER, g->state);
  TEST_ASSERT_TRUE(buzz);  // game over: a long buzz
  for (int i = 0; i < 40; i++) app_on_tick(&app, t += 25, &fx);  // the explosion plays out
  render_golden_at("prism_app_over_switch", g->ended_at + PRISM_GUARD_MS + 1000);  // A AGAIN
  app.pad.connected = false;
  press(BTN_CIRCLE, 0);
  open_app(MENU_APP_PRISM);  // after game over the menu starts a fresh run on the title
  TEST_ASSERT_EQUAL(PRISM_TITLE, g->state);
  TEST_ASSERT_EQUAL_INT(0, g->score);
}

static void test_prism_is_playable_from_the_web_remote_hold(void) {
  // No controller: the web page's Remote holds ✕ and ↓ (POST /api/v1/input action "down"), the ship fires and moves.
  open_app(MENU_APP_PRISM);
  press(BTN_CROSS, 0);  // start
  prism_t* g = &app.prism;
  app.pad.connected = false;
  uint32_t t = now;
  app.remote_held = BTN_CROSS | BTN_DOWN;
  app.remote_until = t + 10000;
  int y0 = (int)g->y;
  for (int i = 0; i < 10; i++) app_on_tick(&app, t += 25, &fx);
  int shots = 0;
  for (int i = 0; i < PRISM_SHOTS; i++) shots += g->shots[i].used;
  TEST_ASSERT_TRUE(shots > 0);
  TEST_ASSERT_TRUE((int)g->y > y0);
  app.remote_held = 0;  // let go: it stops firing
  for (int i = 0; i < 40; i++) app_on_tick(&app, t += 25, &fx);
  shots = 0;
  for (int i = 0; i < PRISM_SHOTS; i++) shots += g->shots[i].used;
  TEST_ASSERT_EQUAL_INT(0, shots);
}

// ================================================================ NETWORK (mode + WIFI ON/OFF, SET UP, FORGET)

// The device on WiFi, as the shell reports it.
static void wifi_up(void) {
  app_set_unit(&app, "2374");
  app_set_setup(&app, "", "", "", "HomeNet", "", "");
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt-2374.local");
  app_set_net_alias(&app, "claude-tidbyt.local", false);
}

static const char* menu_path_last(void) {
  static char path[APP_MENU_DEPTH + 1][32];
  int d = app_menu_path(&app, path, APP_MENU_DEPTH + 1);
  return path[d - 1];
}

static void test_network_row_opens_the_network_level(void) {
  menu_item_t items[APP_MENU_MAX];
  int base = app_menu_items(&app, items, APP_MENU_MAX);  // sim / no WiFi: no NETWORK row
  app_set_network(&app, "joining", "", "claude-tidbyt.local");
  TEST_ASSERT_EQUAL_INT(base + 1, app_menu_items(&app, items, APP_MENU_MAX));
  wifi_up();
  render_golden("claude_empty_wifi");  // boot screen: address to type into Claude, unit id in the footer
  open_app(MENU_INFO_NETWORK);  // ✕ on NETWORK: its own menu level, never the radio or the controller
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_STRING("network", menu_path_last());
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_WIFI));
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_BT_PAIR));
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_INT(5, n);
  TEST_ASSERT_EQUAL(MENU_NET_STATUS, items[0].kind);
  TEST_ASSERT_EQUAL(MENU_NET_WIFI, items[1].kind);
  TEST_ASSERT_EQUAL(MENU_NET_CHOOSE, items[2].kind);
  TEST_ASSERT_EQUAL(MENU_NET_SETUP, items[3].kind);
  TEST_ASSERT_EQUAL(MENU_NET_FORGET, items[4].kind);
  TEST_ASSERT_EQUAL_INT(0, app.menu_cursor);  // on the status row
  render_golden("network_menu");
  press(BTN_CROSS, 0);  // ✕ on the status row: the details screen
  TEST_ASSERT_EQUAL(VIEW_NET, app.view);
  render_golden("network_info");
  press(BTN_CROSS, 0);  // nothing to do here but go back
  TEST_ASSERT_EQUAL(VIEW_NET, app.view);
  press(BTN_CIRCLE, 0);  // ○ → the NETWORK level again
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_STRING("network", menu_path_last());
  press(BTN_CIRCLE, 0);  // ○ → HOME, on the NETWORK row
  TEST_ASSERT_EQUAL_STRING("home", menu_path_last());
  n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL(MENU_INFO_NETWORK, items[app_menu_resolve(&app, items, n)].kind);
  press(BTN_CIRCLE, 0);  // ○ on HOME → out of the menu (not back into NETWORK)
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_WIFI));
}

static void test_wifi_off_and_on_from_the_tidbyt(void) {
  wifi_up();
  open_app(MENU_INFO_NETWORK);
  menu_select(MENU_NET_WIFI, -1);
  render_golden("network_menu_wifi_on");
  press(BTN_CROSS, 0);  // WIFI ON → OFF
  TEST_ASSERT_EQUAL_INT(1, count_fx(FX_WIFI));
  TEST_ASSERT_EQUAL(WIFI_OFF, last_fx(FX_WIFI)->wifi_op);
  TEST_ASSERT_FALSE(app.wifi_enabled);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);  // stays on the row
  app_set_network(&app, "off", "", "");  // the shell: radio off
  app_set_net_alias(&app, "", false);
  TEST_ASSERT_EQUAL(NET_MODE_USB, app_net_mode(&app));
  render_golden("network_menu_usb_only");
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL(MENU_NET_WIFI, items[app_menu_resolve(&app, items, n)].kind);
  menu_select(MENU_NET_STATUS, -1);
  press(BTN_CROSS, 0);
  render_golden("network_info_usb_only");
  press(BTN_CIRCLE, 0);
  menu_select(MENU_NET_WIFI, -1);
  fx_free(&fx);
  press(BTN_CROSS, 0);  // OFF → ON
  TEST_ASSERT_EQUAL(WIFI_ON, last_fx(FX_WIFI)->wifi_op);
  TEST_ASSERT_TRUE(app.wifi_enabled);
}

static void test_forget_wifi_asks_first(void) {
  wifi_up();
  open_app(MENU_INFO_NETWORK);
  menu_select(MENU_NET_FORGET, -1);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_STRING("forget", menu_path_last());
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL_INT(2, n);
  TEST_ASSERT_EQUAL(MENU_FORGET_NO, items[app_menu_resolve(&app, items, n)].kind);  // the safe answer is selected
  render_golden("network_forget_confirm");
  press(BTN_CROSS, 0);  // NO
  TEST_ASSERT_EQUAL_STRING("network", menu_path_last());
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_WIFI));
  TEST_ASSERT_EQUAL_STRING("HomeNet", app.wifi_ssid);
  menu_select(MENU_NET_FORGET, -1);
  press(BTN_CROSS, 0);
  press(BTN_CIRCLE, 0);  // ○ on the confirm = no
  TEST_ASSERT_EQUAL_STRING("network", menu_path_last());
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_WIFI));
  menu_select(MENU_NET_FORGET, -1);
  press(BTN_CROSS, 0);
  menu_select(MENU_FORGET_YES, -1);
  press(BTN_CROSS, 0);  // YES
  TEST_ASSERT_EQUAL_INT(1, count_fx(FX_WIFI));
  TEST_ASSERT_EQUAL(WIFI_FORGET, last_fx(FX_WIFI)->wifi_op);
  TEST_ASSERT_NULL(last_fx(FX_WIFI)->body);  // no password travels
  TEST_ASSERT_EQUAL_STRING("", app.wifi_ssid);
  TEST_ASSERT_EQUAL_STRING("network", menu_path_last());
  n = app_menu_items(&app, items, APP_MENU_MAX);  // nothing saved, WiFi on: status + CHOOSE WIFI + SET UP WIFI
  TEST_ASSERT_EQUAL_INT(3, n);
  TEST_ASSERT_EQUAL(MENU_NET_CHOOSE, items[1].kind);
  TEST_ASSERT_EQUAL(MENU_NET_SETUP, items[2].kind);
}

// CHOOSE WIFI: pick a scanned network and type its password with the controller; the controller stays connected
// (no setup network), the password is never logged, travels only in the join effect, and is wiped afterwards.
static void test_choose_wifi_and_type_the_password_on_the_tidbyt(void) {
  app_set_network(&app, "off", "", "");
  open_app(MENU_INFO_NETWORK);
  menu_select(MENU_NET_CHOOSE, -1);
  fx_free(&fx);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_WIFI_PICK, app.view);
  TEST_ASSERT_EQUAL(WIFI_SCAN, last_fx(FX_WIFI)->wifi_op);  // a station scan, not the setup network
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_BT_PAIR));
  render_golden("wifi_pick_scanning");
  static const char* ssids[] = {"HomeNet", "HomeNet-5G", "Cafe Guest", "Neighbour"};
  static const int8_t rssi[] = {-45, -66, -80, -88};
  static const bool secure[] = {true, true, false, true};
  app_set_scan(&app, 4, ssids, rssi, secure);
  render_golden("wifi_pick_list");
  press(BTN_UP, 0);  // wraps to the last
  TEST_ASSERT_EQUAL_INT(3, app.wpick.cursor);
  press(BTN_DOWN, 0);
  press(BTN_CROSS, 0);  // HomeNet: secure → the keyboard
  TEST_ASSERT_EQUAL(VIEW_WIFI_KEYS, app.view);
  TEST_ASSERT_EQUAL_STRING("HomeNet", app.wpick.ssid);
  render_golden("wifi_keys_empty");
  // type "c0rRect!": c (page abc, row 0 col 2) …
  const struct { uint8_t page, ky, kx; } keys[] = {{0, 0, 2}, {0, 2, 6}, {0, 1, 7}, {1, 1, 7}, {0, 0, 4}, {0, 0, 2}, {0, 1, 9}, {1, 2, 6}};
  for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
    app.wpick.page = keys[i].page;
    app.wpick.ky = keys[i].ky;
    app.wpick.kx = keys[i].kx;
    press(BTN_CROSS, 0);
  }
  TEST_ASSERT_EQUAL_STRING("c0rRect!", app.wpick.pw);
  press(BTN_SQUARE, 0);  // delete the "!"
  TEST_ASSERT_EQUAL_STRING("c0rRect", app.wpick.pw);
  fx_free(&fx);
  press(BTN_OPTIONS, 0);  // 7 characters: WPA needs 8, nothing is sent
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_WIFI));
  app.wpick.page = 1, app.wpick.ky = 2, app.wpick.kx = 6;
  press(BTN_CROSS, 0);
  press(BTN_R1, 0);  // pages: abc → ABC → #+= → abc
  TEST_ASSERT_EQUAL_INT(2, app.wpick.page);
  press(BTN_L1, 0);
  TEST_ASSERT_EQUAL_INT(1, app.wpick.page);
  press(BTN_TRIANGLE, 0);  // show it (case by colour)
  render_golden("wifi_keys_shown");
  press(BTN_OPTIONS, 0);  // join
  TEST_ASSERT_EQUAL(VIEW_WIFI_PICK, app.view);
  TEST_ASSERT_EQUAL(WIFI_JOIN, last_fx(FX_WIFI)->wifi_op);
  TEST_ASSERT_EQUAL_STRING("HomeNet", last_fx(FX_WIFI)->ssid);
  TEST_ASSERT_EQUAL_STRING("c0rRect!", last_fx(FX_WIFI)->body);
  render_golden("wifi_pick_joining");
  app_set_setup(&app, "", "", "", "HomeNet", "ok", "HomeNet");
  app_set_network(&app, "up", "192.168.1.42", "claude-tidbyt-2374.local");
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL_STRING("", app.wpick.pw);  // wiped once it worked
  TEST_ASSERT_EQUAL_INT(0, app.wpick.pw_len);
  fx_free(&fx);
  press(BTN_CIRCLE, 0);  // back to NETWORK: the scan ends (the radio stays for the saved network)
  TEST_ASSERT_EQUAL_STRING("network", menu_path_last());
  TEST_ASSERT_EQUAL(WIFI_SCAN_END, last_fx(FX_WIFI)->wifi_op);
}

static void test_choose_an_open_network_joins_without_a_keyboard_and_leaving_wipes(void) {
  app_set_network(&app, "off", "", "");
  open_app(MENU_INFO_NETWORK);
  menu_select(MENU_NET_CHOOSE, -1);
  press(BTN_CROSS, 0);
  static const char* ssids[] = {"Cafe Guest", "HomeNet"};
  static const int8_t rssi[] = {-50, -60};
  static const bool secure[] = {false, true};
  app_set_scan(&app, 2, ssids, rssi, secure);
  fx_free(&fx);
  press(BTN_CROSS, 0);  // open network: straight to joining
  TEST_ASSERT_EQUAL(VIEW_WIFI_PICK, app.view);
  TEST_ASSERT_EQUAL(WIFI_JOIN, last_fx(FX_WIFI)->wifi_op);
  TEST_ASSERT_EQUAL_STRING("", last_fx(FX_WIFI)->body);
  app_set_setup(&app, "", "", "", "", "failed", "Cafe Guest");
  render_golden("wifi_pick_failed");
  press(BTN_DOWN, 0);
  press(BTN_CROSS, 0);  // HomeNet → keyboard, type a little, then PS away
  app.wpick.ky = 0, app.wpick.kx = 0;
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_INT(1, app.wpick.pw_len);
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL_INT(0, app.wpick.pw_len);  // nothing left in memory
  TEST_ASSERT_EQUAL_STRING("", app.wpick.pw);
}

static void test_set_up_wifi_from_the_network_menu(void) {
  app_set_network(&app, "off", "", "");
  open_app(MENU_INFO_NETWORK);
  menu_select(MENU_NET_SETUP, -1);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_SETUP, app.view);
  TEST_ASSERT_EQUAL(WIFI_SETUP_ON, last_fx(FX_WIFI)->wifi_op);
  press(BTN_CIRCLE, 0);  // ○ closes setup → back on the NETWORK level, on SET UP WIFI
  TEST_ASSERT_EQUAL(WIFI_SETUP_OFF, last_fx(FX_WIFI)->wifi_op);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  TEST_ASSERT_EQUAL_STRING("network", menu_path_last());
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_EQUAL(MENU_NET_SETUP, items[app_menu_resolve(&app, items, n)].kind);
}

static void test_mode_strings_say_who_can_connect(void) {
  char t[24], d[128];
  app_net_mode_text(&app, " - ", t, sizeof(t), d, sizeof(d));  // no WiFi in this build (plain sim)
  TEST_ASSERT_EQUAL(NET_MODE_NONE, app_net_mode(&app));
  TEST_ASSERT_EQUAL_STRING("none", app_net_mode_id(app_net_mode(&app)));
  TEST_ASSERT_EQUAL_STRING("Simulator", t);
  wifi_up();
  app_net_mode_text(&app, " · ", t, sizeof(t), d, sizeof(d));
  TEST_ASSERT_EQUAL_STRING("wifi", app_net_mode_id(app_net_mode(&app)));
  TEST_ASSERT_EQUAL_STRING("WiFi", t);
  TEST_ASSERT_EQUAL_STRING("192.168.1.42 · HomeNet · open to computers on this network", d);
  app_set_network(&app, "joining", "", "claude-tidbyt-2374.local");
  app_net_mode_text(&app, " · ", t, sizeof(t), d, sizeof(d));
  TEST_ASSERT_EQUAL_STRING("HomeNet · connecting...", d);
  app_set_network(&app, "off", "", "");
  app_set_wifi_enabled(&app, false);
  app_net_mode_text(&app, " · ", t, sizeof(t), d, sizeof(d));
  TEST_ASSERT_EQUAL_STRING("usb", app_net_mode_id(app_net_mode(&app)));
  TEST_ASSERT_EQUAL_STRING("USB only", t);
  TEST_ASSERT_EQUAL_STRING("this Mac (bridge) · for debugging · WiFi is off", d);
  app_set_wifi_enabled(&app, true);
  app_set_setup(&app, "", "", "", "", "", "");
  app_net_mode_text(&app, " · ", t, sizeof(t), d, sizeof(d));
  TEST_ASSERT_EQUAL_STRING("this Mac (bridge) · for debugging · no WiFi set up", d);
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "", "", "");
  app_set_network(&app, "setup", "", "");
  app_net_mode_text(&app, " · ", t, sizeof(t), d, sizeof(d));
  TEST_ASSERT_EQUAL_STRING("setup", app_net_mode_id(app_net_mode(&app)));
  TEST_ASSERT_EQUAL_STRING("Setting up WiFi", t);
  TEST_ASSERT_NOT_NULL(strstr(d, "CLAUDE-TIDBYT-2374"));
  TEST_ASSERT_NULL(strstr(d, "48271936"));  // the setup password is only on the LEDs
  char small[8];  // tiny buffers truncate, never overflow
  app_net_mode_text(&app, " · ", small, sizeof(small), small, sizeof(small));
  TEST_ASSERT_TRUE(strlen(small) < sizeof(small));
}

// Setup still closes by itself after APP_SETUP_IDLE_MS without a join attempt (a join restarts the clock): a safety
// net for when the user turned the controller off (see the next test) or walked away.
static void test_wifi_setup_closes_by_itself_so_the_controller_comes_back(void) {
  app.now_ms = now;
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "", "", "");
  app_set_network(&app, "setup", "", "");
  TEST_ASSERT_EQUAL(VIEW_SETUP, app.view);
  TEST_ASSERT_EQUAL_UINT32(APP_SETUP_IDLE_MS, app_setup_left_ms(&app, now));
  now += 20000 - now % 20000 + 6000;  // into the note part of the bottom line (address 5 s, then the note)
  app_on_tick(&app, now, &fx);
  {
    fb_t f;
    app_render(&app, &f, now);  // at this time, not 0: the note shows only after the address
    golden_check(&f, "wifi_setup_closes_by_itself");
  }
  now += APP_SETUP_IDLE_MS - 60000;  // a phone starts a join a minute before the deadline: the clock restarts
  app.now_ms = now;
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "", "joining", "HomeNet");
  app_on_tick(&app, now, &fx);
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "", "failed", "HomeNet");
  now += 120000;
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_WIFI));
  TEST_ASSERT_EQUAL(VIEW_SETUP, app.view);
  now += APP_SETUP_IDLE_MS;  // then nothing: setup closes, Bluetooth comes back (the shell's radio rule)
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL_INT(1, count_fx(FX_WIFI));
  TEST_ASSERT_EQUAL(WIFI_SETUP_OFF, last_fx(FX_WIFI)->wifi_op);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  app_set_network(&app, "off", "", "");
  TEST_ASSERT_EQUAL_UINT32(0, app_setup_left_ms(&app, now));
}

// WiFi setup keeps the controller (the device quiets its link): the note says ○ closes setup and □ is the fallback
// for a phone that can't see the network. □ turns the controller off (shell: pad_pause) until setup ends; ○ works.
static void test_wifi_setup_keeps_the_controller_and_square_turns_it_off(void) {
  app.now_ms = now;
  app_set_setup(&app, "CLAUDE-TIDBYT-2374", "48271936", "192.168.4.1", "", "", "");
  app_set_network(&app, "setup", "", "");
  TEST_ASSERT_EQUAL(VIEW_SETUP, app.view);
  TEST_ASSERT_FALSE(app_setup_pad_off(&app));  // default: the controller stays
  now += 20000 - now % 20000 + 6000;
  app_on_tick(&app, now, &fx);
  {
    fb_t f;
    app_render(&app, &f, now);
    golden_check(&f, "wifi_setup_controller_stays");  // "○ CLOSES SETUP - PHONE CAN'T SEE THE NETWORK? □ ..."
  }
  app.now_ms = now;
  press(BTN_SQUARE, 0);
  TEST_ASSERT_TRUE(app_setup_pad_off(&app));
  TEST_ASSERT_EQUAL(VIEW_SETUP, app.view);  // still on the setup screen
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_WIFI));  // the setup network itself is untouched
  now += 20000;
  {
    fb_t f;
    app_render(&app, &f, now);
    golden_check(&f, "wifi_setup_controller_off");  // the old note: off, closes by itself in m:ss
  }
  press(BTN_SQUARE, 0);  // again: nothing more happens
  TEST_ASSERT_TRUE(app_setup_pad_off(&app));
  app_set_network(&app, "off", "", "");  // setup ends (join, auto-close or the page)
  TEST_ASSERT_FALSE(app_setup_pad_off(&app));
  TEST_ASSERT_FALSE(app.setup_pad_off);  // cleared, so the next setup starts with the controller kept
  // next setup: ○ closes it with the controller
  app.now_ms = now;
  app_set_network(&app, "setup", "", "");
  TEST_ASSERT_FALSE(app_setup_pad_off(&app));
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(WIFI_SETUP_OFF, last_fx(FX_WIFI)->wifi_op);
}

static void test_unit_name_shows_where_two_tidbyts_could_be_confused(void) {
  TEST_ASSERT_EQUAL_STRING("TIDBYT", app.unit_name);  // unknown unit
  app_set_unit(&app, "2374");
  TEST_ASSERT_EQUAL_STRING("TIDBYT 2374", app.unit_name);
  app_set_unit(&app, "ABCDEFGHIJKLMNOPQRSTUVWXYZ");  // hostile / too long: clipped, never overflows
  TEST_ASSERT_TRUE(strlen(app.unit_name) < sizeof(app.unit_name));
  app_set_unit(&app, "2374");
  app_set_network(&app, "off", "", "");
  render_golden("claude_empty_usb_only_unit");  // idle screen: USB ONLY + unit id in the footer
  snprintf(app.token, sizeof(app.token), "dev");
  send("POST", "/api/v1/pair", "{\"name\":\"Chriss-MacBook-Air\"}", NULL, NULL, false, false);
  TEST_ASSERT_TRUE(app.pair.state == PAIR_WAITING);
  render_golden("connect_request_unit");  // header TIDBYT 2374, CONNECT <NAME>?
}


// No controller: the first screens point at the web page's Remote (its address), and the Remote drives the Tidbyt
// through POST /api/v1/input, holds included (games thrust while a page button is held, and let go by themselves).
static void test_no_controller_screens_point_at_the_web_remote(void) {
  app_set_network(&app, "up", "192.168.4.96", "claude-tidbyt-2478.local");
  TEST_ASSERT_FALSE(app.pad.connected);
  { fb_t fb; app_render(&app, &fb, 6200); golden_check(&fb, "claude_empty_no_controller"); }     // "NO CONTROLLER? OPEN"
  { fb_t fb; app_render(&app, &fb, 10200); golden_check(&fb, "claude_empty_no_controller_url"); } // "HTTP://192.168..."
  // the power-on pairing ticker scrolls past its instructions to the address: time the frame from the text widths
  const char* lead = "DUALSENSE: HOLD PS + CREATE   SWITCH PRO / JOY-CON: HOLD SYNC   ";
  int tw = text_width(lead) + text_width("NO CONTROLLER? OPEN HTTP://192.168.4.96");
  uint32_t cycle = TICKER_PAUSE_MS + (uint32_t)(tw + TICKER_GAP) * TICKER_STEP_MS, t0 = cycle * 8;
  app_boot_window(&app, t0, 30000, true);
  { fb_t fb; app_render(&app, &fb, t0 + TICKER_PAUSE_MS + (uint32_t)text_width(lead) * TICKER_STEP_MS);
    golden_check(&fb, "boot_pairing_no_controller_url"); }
}

static void test_web_remote_presses_and_holds(void) {
  now = 50000;
  // a momentary press, as before
  TEST_ASSERT_EQUAL_INT(200, status_of(request("POST", "/api/v1/input", "{\"button\":\"ps\"}", NULL)));
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  request("POST", "/api/v1/input", "{\"button\":\"circle\"}", NULL);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  // down = a press that stays held; hold refreshes it; up lets go
  TEST_ASSERT_EQUAL_INT(200, status_of(request("POST", "/api/v1/input", "{\"button\":\"r2\",\"action\":\"down\"}", NULL)));
  TEST_ASSERT_EQUAL_HEX32(BTN_R2, app_held_roles(&app, 50100));
  TEST_ASSERT_EQUAL_HEX32(0, app_held_roles(&app, 50000 + APP_REMOTE_HOLD_MS));  // the page went quiet: let go
  now = 50500;
  request("POST", "/api/v1/input", "{\"button\":\"r2\",\"action\":\"hold\"}", NULL);
  TEST_ASSERT_EQUAL_HEX32(BTN_R2, app_held_roles(&app, 50000 + APP_REMOTE_HOLD_MS));  // refreshed
  now = 50600;
  request("POST", "/api/v1/input", "{\"button\":\"up\",\"action\":\"down\"}", NULL);
  TEST_ASSERT_EQUAL_HEX32(BTN_R2 | BTN_UP, app_held_roles(&app, 50700));
  now = 50800;
  request("POST", "/api/v1/input", "{\"button\":\"r2\",\"action\":\"up\"}", NULL);
  TEST_ASSERT_EQUAL_HEX32(BTN_UP, app_held_roles(&app, 50900));
  request("POST", "/api/v1/input", "{\"button\":\"up\",\"action\":\"up\"}", NULL);
  TEST_ASSERT_EQUAL_HEX32(0, app_held_roles(&app, 50900));
  // bad input
  TEST_ASSERT_EQUAL_INT(400, status_of(request("POST", "/api/v1/input", "{\"button\":\"cross\",\"action\":\"wiggle\"}", NULL)));
  TEST_ASSERT_EQUAL_INT(400, status_of(request("POST", "/api/v1/input", "{\"button\":\"jump\"}", NULL)));
}

// ================================================================ golden frames (time fixed at t=0)

static void test_golden_home_permission_question_menu(void) {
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

static void test_golden_next_quick_replies_edits_focus(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  finish_turn("mac-a");
  render_golden("claude_home_next");  // ✕ lit in the footer: a reply can be sent
  press(BTN_CROSS, 0);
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

// ================================================================ hooks audit (2026-12-06): new events + fields

static int rumbles(void) {  // FX_PAD effects that buzz (a lightbar change alone has rumble_ms 0)
  int n = 0;
  for (int i = 0; i < fx.n; i++) n += fx.v[i].kind == FX_PAD && fx.v[i].rumble_ms > 0;
  return n;
}

// A body the way the transports hand it to the router: trimmed by hook_body_compact first.
static uint32_t post_compacted(const char* path, char* body, size_t n, const char* host) {
  n = hook_body_compact(body, n, JSONTRIM_DEFAULT_MAX_FIELD, NULL);
  http_req_t r = {.method = "POST", .path = path, .body = body, .body_len = n, .host = host, .req_id = next_id++};
  router_handle(&app, &r, now, &fx);
  return r.req_id;
}

static cJSON* decision_of(uint32_t id) {
  cJSON* root = cJSON_Parse(body_of(id));
  TEST_ASSERT_NOT_NULL(root);
  return root;
}

static void test_exit_plan_mode_allow_echoes_the_whole_plan(void) {
  size_t n;
  char* body = fixture("permission_request_exit_plan", &n);
  uint32_t id = post_compacted("/hooks/decide", body, n, "mac-a");
  free(body);
  TEST_ASSERT_NULL(reply_for(id));  // parked
  TEST_ASSERT_TRUE(app.pending[app.focus_pending].echo_input);
  press(BTN_CROSS, 0);  // YES
  cJSON* root = decision_of(id);
  cJSON* d = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "hookSpecificOutput"), "decision");
  TEST_ASSERT_EQUAL_STRING("allow", cJSON_GetObjectItem(d, "behavior")->valuestring);
  char* raw = fixture("permission_request_exit_plan", NULL);  // the plan as Claude Code sent it, byte for byte
  cJSON* sent = cJSON_Parse(raw);
  TEST_ASSERT_TRUE(cJSON_Compare(cJSON_GetObjectItem(sent, "tool_input"), cJSON_GetObjectItem(d, "updatedInput"), true));
  TEST_ASSERT_NULL(cJSON_GetObjectItem(d, "updatedPermissions"));  // plain YES: no suggestion applied
  cJSON_Delete(sent);
  free(raw);
  cJSON_Delete(root);
}

static void test_exit_plan_mode_always_and_menu_mode_ride_along(void) {
  size_t n;
  char* body = fixture("permission_request_exit_plan", &n);
  uint32_t id = post_compacted("/hooks/decide", body, n, "mac-a");
  free(body);
  strcpy(app.sessions[0].mode_next, "auto");  // MODE picked in the PS menu
  press(BTN_CROSS, BTN_R2);  // R2+✕ = ALWAYS (the acceptEdits suggestion)
  cJSON* root = decision_of(id);
  cJSON* d = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "hookSpecificOutput"), "decision");
  TEST_ASSERT_NOT_NULL(cJSON_GetObjectItem(cJSON_GetObjectItem(d, "updatedInput"), "plan"));
  TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(cJSON_GetObjectItem(d, "updatedPermissions")));
  cJSON_Delete(root);
}

static void test_other_tools_never_get_an_updated_input(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  press(BTN_CROSS, 0);
  TEST_ASSERT_NULL(strstr(body_of(id), "updatedInput"));  // a trimmed Bash command must never replace the real one
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
}

static void test_exit_plan_mode_too_long_to_echo_goes_to_the_terminal(void) {
  size_t cap = JSONTRIM_VERBATIM_MAX + 4096;
  char* body = malloc(cap + 512);
  int k = snprintf(body, 512, "{\"hook_event_name\":\"PermissionRequest\",\"session_id\":\"s1\",\"cwd\":\"/x/proj\","
                              "\"tool_name\":\"ExitPlanMode\",\"tool_input\":{\"plan\":\"");
  memset(body + k, 'p', cap);
  strcpy(body + k + cap, "\"}}");
  uint32_t id = post_compacted("/hooks/decide", body, strlen(body), "mac-a");
  free(body);
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));  // answered at once: the terminal asks
  TEST_ASSERT_EQUAL_INT(0, app_pending_count(&app));
  const session_t* s = &app.sessions[0];
  TEST_ASSERT_EQUAL(SESS_NEEDS_YOU, s->status);
  TEST_ASSERT_TRUE(s->needs_terminal);
  TEST_ASSERT_EQUAL_STRING("ExitPlanMode", s->tool);
  press(BTN_CROSS, 0);  // nothing parked: ✕ says where to answer
  TEST_ASSERT_EQUAL_STRING("ANSWER IN TERMINAL", app.hint);
  hook("/hooks", "PostToolUse", "s1", "mac-a", "\"tool_name\":\"ExitPlanMode\"");  // answered there
  TEST_ASSERT_EQUAL(SESS_THINKING, s->status);
  TEST_ASSERT_FALSE(s->needs_terminal);
}

static void test_stop_failure_leaves_thinking_and_shows_the_error_briefly(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  TEST_ASSERT_EQUAL(SESS_THINKING, app.sessions[0].status);
  fx_free(&fx);
  uint32_t id = post("/hooks", "stop_failure_rate_limit", "mac-a");
  TEST_ASSERT_EQUAL_STRING("{}", body_of(id));  // output ignored by Claude Code anyway
  const session_t* s = &app.sessions[0];
  TEST_ASSERT_EQUAL(SESS_IDLE, s->status);
  TEST_ASSERT_EQUAL_STRING("RATE LIMIT", s->error);
  TEST_ASSERT_EQUAL_STRING("API Error: Rate limit reached", s->detail);
  TEST_ASSERT_TRUE(app_session_error_showing(s, now));
  TEST_ASSERT_EQUAL_INT(1, rumbles());  // a buzz
  render_golden("claude_api_error");
  TEST_ASSERT_TRUE(app_session_error_showing(s, now + APP_ERROR_SHOW_MS - 1));
  TEST_ASSERT_FALSE(app_session_error_showing(s, now + APP_ERROR_SHOW_MS));  // briefly, then READY
  TEST_ASSERT_TRUE(app_session_error_showing(s, now - 5));  // a frame timed just before the hook
  post("/hooks", "user_prompt_submit", "mac-a");  // next turn: gone
  TEST_ASSERT_EQUAL_STRING("", s->error);
  TEST_ASSERT_EQUAL_STRING("API ERROR", app_api_error_label("something_new"));
  TEST_ASSERT_EQUAL_STRING("API OVERLOADED", app_api_error_label("server_error"));
  TEST_ASSERT_EQUAL_STRING("BILLING", app_api_error_label("billing_error"));
}

static void test_stop_failure_error_timer_survives_the_clock_wrap(void) {
  now = 0xFFFFFF00u;
  post("/hooks", "stop_failure_rate_limit", "mac-a");
  TEST_ASSERT_TRUE(app_session_error_showing(&app.sessions[0], now + 1000));  // wrapped past 0
  TEST_ASSERT_FALSE(app_session_error_showing(&app.sessions[0], now + APP_ERROR_SHOW_MS + 1));
}

static void test_stop_failure_reports_a_pending_stop_as_too_late(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  app.sessions[0].stop_requested = true;
  post("/hooks", "stop_failure_rate_limit", "mac-a");
  TEST_ASSERT_FALSE(app.sessions[0].stop_requested);
  TEST_ASSERT_EQUAL(STOP_TOO_LATE, app.sessions[0].stop_outcome);
}

static void test_subagents_are_counted_by_id_and_internal_agents_ignored(void) {
  const session_t* s;
  post("/hooks", "subagent_start_explore", "mac-a");
  s = &app.sessions[0];
  TEST_ASSERT_EQUAL_INT(1, s->subagents);
  post("/hooks", "subagent_start_explore", "mac-a");  // resumed / teammate message: same agent
  TEST_ASSERT_EQUAL_INT(1, s->subagents);
  post("/hooks", "subagent_stop_internal", "mac-a");  // prompt suggestion / btw: agent_type ""
  TEST_ASSERT_EQUAL_INT(1, s->subagents);
  hook("/hooks", "SubagentStop", "abc12345-0000-4000-8000-000000000001", "mac-a",
       "\"agent_id\":\"never-started\",\"agent_type\":\"main-agent\"");  // --agent session's internal agent
  TEST_ASSERT_EQUAL_INT(1, s->subagents);
  hook("/hooks", "SubagentStart", "abc12345-0000-4000-8000-000000000001", "mac-a", "\"agent_type\":\"\"");
  TEST_ASSERT_EQUAL_INT(1, s->subagents);
  post("/hooks", "subagent_stop_explore", "mac-a");
  TEST_ASSERT_EQUAL_INT(0, s->subagents);
  post("/hooks", "subagent_stop_explore", "mac-a");  // duplicate
  TEST_ASSERT_EQUAL_INT(0, s->subagents);
}

static void test_subagent_table_overflow_and_end_of_turn_reset(void) {
  char extra[96];
  for (int i = 0; i < APP_MAX_AGENTS + 3; i++) {
    snprintf(extra, sizeof(extra), "\"agent_id\":\"ag%02d\",\"agent_type\":\"Explore\"", i);
    hook("/hooks", "SubagentStart", "s1", "mac-a", extra);
    fx_free(&fx);
  }
  TEST_ASSERT_EQUAL_INT(APP_MAX_AGENTS + 3, app.sessions[0].subagents);  // past the table: still counted
  post_json("/hooks", "{\"hook_event_name\":\"Stop\",\"session_id\":\"s1\",\"background_tasks\":"
                      "[{\"id\":\"t\",\"type\":\"subagent\",\"description\":\"review\"}]}", "mac-a");
  TEST_ASSERT_EQUAL_INT(APP_MAX_AGENTS + 3, app.sessions[0].subagents);  // one runs in the background: keep
  hook("/hooks", "Stop", "s1", "mac-a", "\"background_tasks\":[]");  // turn over, nothing in the background
  TEST_ASSERT_EQUAL_INT(0, app.sessions[0].subagents);
  hook("/hooks", "SubagentStart", "s1", "mac-a", "\"agent_type\":\"Explore\"");  // no agent_id (older Claude Code)
  TEST_ASSERT_EQUAL_INT(1, app.sessions[0].subagents);
  hook("/hooks", "SubagentStop", "s1", "mac-a", "\"agent_type\":\"Explore\"");
  TEST_ASSERT_EQUAL_INT(0, app.sessions[0].subagents);
  hook("/hooks", "Stop", "s1", "mac-a", NULL);  // no background_tasks field: can't tell, nothing changes
  TEST_ASSERT_EQUAL_INT(0, app.sessions[0].subagents);
}

static void test_tool_failure_and_auto_denial_say_what_happened(void) {
  post("/hooks", "pre_tool_use_bash", "mac-a");
  post("/hooks", "post_tool_use_failure_bash", "mac-a");
  TEST_ASSERT_EQUAL(SESS_THINKING, app.sessions[0].status);
  TEST_ASSERT_EQUAL_STRING("Bash failed: Exit code 1", app.sessions[0].detail);
  hook("/hooks", "PostToolUseFailure", "abc12345-0000-4000-8000-000000000001", "mac-a",
       "\"tool_name\":\"Bash\",\"error\":\"Exit code 130\",\"is_interrupt\":true");
  TEST_ASSERT_EQUAL_STRING("Bash interrupted", app.sessions[0].detail);
  hook("/hooks", "PostToolUseFailure", "abc12345-0000-4000-8000-000000000001", "mac-a", "\"tool_name\":\"WebFetch\"");
  TEST_ASSERT_EQUAL_STRING("WebFetch failed", app.sessions[0].detail);
  post("/hooks", "permission_denied_auto", "mac-a");
  TEST_ASSERT_EQUAL_STRING("auto mode denied Bash: Deleting build output was not requested", app.sessions[0].detail);
}

static void test_terminal_notifications_mark_the_session_needs_you(void) {
  post("/hooks", "pre_tool_use_bash", "mac-a");
  fx_free(&fx);
  post("/hooks", "notification_permission", "mac-a");  // e.g. a sandbox network prompt we never parked
  const session_t* s = &app.sessions[0];
  TEST_ASSERT_EQUAL(SESS_NEEDS_YOU, s->status);
  TEST_ASSERT_TRUE(s->needs_terminal);
  TEST_ASSERT_EQUAL_STRING("Run unit tests", s->detail);  // keeps what it is asking about
  TEST_ASSERT_EQUAL_INT(1, rumbles());
  fx_free(&fx);
  post("/hooks", "notification_permission", "mac-a");  // the same prompt again: no second buzz
  TEST_ASSERT_EQUAL_INT(0, rumbles());
  post("/hooks", "post_tool_use_bash", "mac-a");  // answered in the terminal
  TEST_ASSERT_EQUAL(SESS_THINKING, s->status);
  TEST_ASSERT_FALSE(s->needs_terminal);
  hook("/hooks", "Notification", "abc12345-0000-4000-8000-000000000001", "mac-a",
       "\"notification_type\":\"elicitation_dialog\",\"message\":\"MCP server wants your API key\"");
  TEST_ASSERT_EQUAL(SESS_NEEDS_YOU, s->status);
  TEST_ASSERT_EQUAL_STRING("MCP server wants your API key", s->detail);
  hook("/hooks", "Notification", "abc12345-0000-4000-8000-000000000001", "mac-a",
       "\"notification_type\":\"elicitation_complete\"");
  TEST_ASSERT_EQUAL(SESS_THINKING, s->status);
  hook("/hooks", "Notification", "abc12345-0000-4000-8000-000000000001", "mac-a",
       "\"notification_type\":\"auth_success\"");  // nothing to show
  TEST_ASSERT_EQUAL(SESS_THINKING, s->status);
}

static void test_notification_never_overrides_a_parked_prompt(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  hook("/hooks", "Notification", "abc12345-0000-4000-8000-000000000001", "mac-a",
       "\"notification_type\":\"permission_prompt\",\"message\":\"Claude needs your permission\"");
  TEST_ASSERT_FALSE(app.sessions[0].needs_terminal);
  press(BTN_CROSS, 0);  // the Tidbyt's prompt still answers it
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
}

static void test_clear_hands_the_focus_word_to_the_next_session(void) {
  hook("/hooks", "SessionStart", "old", "mac-a", "\"source\":\"startup\"");
  app_set_focus(&app, "mac-a", "old", "tests", now);
  hook("/hooks", "SessionEnd", "old", "mac-a", "\"reason\":\"clear\"");
  now += 500;
  hook("/hooks", "SessionStart", "new", "mac-a", "\"source\":\"clear\"");
  int si = session_by_id("new");
  TEST_ASSERT_EQUAL_STRING("TESTS", app.sessions[si].focus);
  // only once, only /clear, only the same machine + project, only soon after
  hook("/hooks", "SessionStart", "other", "mac-a", "\"source\":\"clear\"");
  TEST_ASSERT_EQUAL_STRING("", app.sessions[session_by_id("other")].focus);
  hook("/hooks", "SessionEnd", "new", "mac-a", "\"reason\":\"clear\"");
  hook("/hooks", "SessionStart", "elsewhere", "mac-b", "\"source\":\"clear\"");
  TEST_ASSERT_EQUAL_STRING("", app.sessions[session_by_id("elsewhere")].focus);
  hook("/hooks", "SessionEnd", "other", "mac-a", "\"reason\":\"other\"");  // a plain exit: nothing handed over
  hook("/hooks", "SessionStart", "x2", "mac-a", "\"source\":\"clear\"");
  TEST_ASSERT_EQUAL_STRING("", app.sessions[session_by_id("x2")].focus);
  app_set_focus(&app, "mac-a", "x2", "late", now);
  hook("/hooks", "SessionEnd", "x2", "mac-a", "\"reason\":\"clear\"");
  now += APP_HANDOFF_MS + 1;
  hook("/hooks", "SessionStart", "x3", "mac-a", "\"source\":\"clear\"");
  TEST_ASSERT_EQUAL_STRING("", app.sessions[session_by_id("x3")].focus);
}

static void test_compaction_session_start_keeps_the_turn_going(void) {
  post("/hooks", "user_prompt_submit", "mac-a");
  hook("/hooks", "SessionStart", "abc12345-0000-4000-8000-000000000001", "mac-a", "\"source\":\"compact\"");
  TEST_ASSERT_EQUAL(SESS_THINKING, app.sessions[0].status);  // not READY in the middle of a turn
  TEST_ASSERT_EQUAL_STRING("compacted the conversation", app.sessions[0].detail);
}

static void test_background_tasks_are_kept_by_name(void) {
  post("/hooks", "stop_background", "mac-a");
  const session_t* s = &app.sessions[0];
  TEST_ASSERT_EQUAL_INT(2, s->bg_tasks);
  TEST_ASSERT_EQUAL_INT(2, s->n_bg);
  TEST_ASSERT_EQUAL_STRING("tail logs", s->bg[0].label);
  char* st = api_state_json(&app);
  cJSON* root = cJSON_Parse(st);
  cJSON* bg = cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(root, "sessions"), 0), "bg");
  TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(bg));
  TEST_ASSERT_EQUAL_STRING("subagent", cJSON_GetObjectItem(cJSON_GetArrayItem(bg, 1), "type")->valuestring);
  TEST_ASSERT_EQUAL_STRING("Review the diff", cJSON_GetObjectItem(cJSON_GetArrayItem(bg, 1), "label")->valuestring);
  cJSON_Delete(root);
  free(st);
  render_golden("claude_home_done_tasks");  // footer: 2 TASKS (not all shells)
}

int main(void) {
  UNITY_BEGIN();
  // sessions & status hooks
  RUN_TEST(test_status_hooks_drive_the_session_through_a_turn);
  RUN_TEST(test_bash_description_is_shown_instead_of_the_command);
  RUN_TEST(test_same_session_id_on_two_machines_is_two_sessions);
  RUN_TEST(test_long_machine_name_stays_one_session);
  RUN_TEST(test_overlong_session_id_stays_one_session);
  RUN_TEST(test_unknown_hook_event_is_answered_and_ignored);
  RUN_TEST(test_subagent_count_never_goes_negative);
  RUN_TEST(test_full_session_table_evicts_the_least_recent_session);
  RUN_TEST(test_eviction_never_drops_a_session_waiting_on_you);
  RUN_TEST(test_session_end_releases_its_prompts);
  RUN_TEST(test_reset_clears_sessions_and_releases_prompts);
  // permission prompts
  RUN_TEST(test_permission_is_parked_then_allowed_with_cross);
  RUN_TEST(test_triangle_denies_a_permission);
  RUN_TEST(test_r2_cross_is_always_allow);
  RUN_TEST(test_arrows_move_the_underline_and_cross_presses_it);
  RUN_TEST(test_prompt_without_a_suggestion_offers_only_yes_and_no);
  RUN_TEST(test_always_on_a_file_write_is_edits_for_the_session);
  RUN_TEST(test_prompts_from_several_machines_are_answered_oldest_first);
  RUN_TEST(test_l1_r1_flip_between_waiting_prompts);
  RUN_TEST(test_cross_on_home_opens_this_sessions_prompt_first);
  RUN_TEST(test_full_prompt_table_answers_the_extra_prompt_at_once);
  RUN_TEST(test_timeout_answers_empty_so_the_terminal_asks);
  RUN_TEST(test_each_prompt_times_out_on_its_own_deadline);
  RUN_TEST(test_prompt_timeout_survives_uptime_wraparound);
  RUN_TEST(test_client_hangup_clears_the_prompt_without_a_reply);
  // AskUserQuestion
  RUN_TEST(test_question_picker_answers_two_questions);
  RUN_TEST(test_multi_select_sends_only_with_something_chosen);
  RUN_TEST(test_triangle_declines_a_question);
  RUN_TEST(test_question_without_questions_is_not_parked);
  RUN_TEST(test_decide_endpoint_ignores_non_decisions);
  // button grammar
  RUN_TEST(test_circle_is_back_on_every_screen);
  RUN_TEST(test_ps_opens_the_menu_from_every_screen);
  RUN_TEST(test_ps_menu_lists_sessions_then_apps);
  RUN_TEST(test_menu_cursor_moves_wraps_and_remembers_the_session);
  RUN_TEST(test_menu_selection_follows_its_item_when_rows_move);
  RUN_TEST(test_menu_survives_a_session_ending_under_the_cursor);
  RUN_TEST(test_set_pad_keeps_the_name_only_while_connected);
  RUN_TEST(test_home_menu_has_no_stop_row_only_sessions_and_apps);
  RUN_TEST(test_session_submenu_rows_follow_the_session);
  RUN_TEST(test_circle_climbs_the_menu_one_level_at_a_time);
  RUN_TEST(test_circle_on_home_returns_to_the_app_you_came_from);
  RUN_TEST(test_mode_pick_rides_on_the_next_yes);
  RUN_TEST(test_mode_applies_at_the_next_safe_tool_step);
  RUN_TEST(test_mode_switch_never_auto_approves_anything_that_matters);
  RUN_TEST(test_mode_switch_with_a_long_working_directory);
  RUN_TEST(test_mode_forced_ask_expires);
  RUN_TEST(test_say_rides_on_the_next_tool_step_once);
  RUN_TEST(test_say_to_a_finished_session_wakes_it);
  RUN_TEST(test_say_checks_its_input);
  RUN_TEST(test_mode_pick_current_cancels_and_no_does_not_send_it);
  RUN_TEST(test_name_level_quick_picks_set_and_clear_the_name);
  RUN_TEST(test_suggested_names_are_sorted_unique_and_short);
  RUN_TEST(test_pick_a_name_browses_jumps_letters_and_picks);
  RUN_TEST(test_type_a_name_types_deletes_saves_and_cancels);
  RUN_TEST(test_naming_a_session_that_ends_saves_nothing);
  RUN_TEST(test_name_level_offers_the_repo_and_the_branch);
  RUN_TEST(test_home_shows_repo_branch_and_ai_title);
  RUN_TEST(test_session_ending_under_its_submenu_falls_back_to_home);
  RUN_TEST(test_state_reports_menu_path_and_row);
  RUN_TEST(test_controller_test_keeps_every_button_but_ps);
  RUN_TEST(test_unused_buttons_do_nothing_anywhere);
  RUN_TEST(test_ps_backs_out_of_a_prompt_and_cross_reopens_it);
  RUN_TEST(test_circle_on_a_prompt_is_back_and_it_keeps_waiting);
  RUN_TEST(test_a_new_prompt_interrupts_the_menu_and_apps);
  RUN_TEST(test_cross_stop_screen_then_cross_stops_at_the_next_hook);
  RUN_TEST(test_stop_on_pre_tool_use_also_denies_the_tool);
  RUN_TEST(test_stop_on_a_permission_request_denies_with_interrupt);
  RUN_TEST(test_text_only_turn_finishes_before_the_stop_lands);
  RUN_TEST(test_stop_screen_after_claude_finished_stops_nothing);
  RUN_TEST(test_cross_with_nothing_to_do_shows_a_hint);
  RUN_TEST(test_hint_shows_for_a_moment_then_clears);
  RUN_TEST(test_hint_shows_across_uptime_wraparound);
  // DONE · NEXT?
  RUN_TEST(test_stop_finishes_at_once_and_old_decide_stop_is_status_only);
  RUN_TEST(test_every_finished_session_offers_next_and_a_reply_wakes_claude);
  RUN_TEST(test_quick_replies_list_and_their_instructions);
  RUN_TEST(test_thats_all_and_triangle_answer_nothing);
  RUN_TEST(test_circle_on_next_is_back_and_the_poll_stays);
  RUN_TEST(test_typing_in_the_terminal_or_a_newer_stop_releases_the_poll);
  RUN_TEST(test_session_end_clear_and_hangup_release_polls);
  RUN_TEST(test_poll_deadline_and_clock_wrap);
  RUN_TEST(test_polls_have_their_own_table_and_never_crowd_out_prompts);
  RUN_TEST(test_removing_a_computer_releases_its_polls);
  RUN_TEST(test_a_prompt_still_comes_first_on_cross);
  // focus word
  RUN_TEST(test_focus_word_replaces_the_spinner_word);
  RUN_TEST(test_focus_word_keeps_only_printable_ascii);
  RUN_TEST(test_focus_creates_an_unknown_session);
  RUN_TEST(test_nickname_endpoint_and_state_show_nickname_branch_title);
  RUN_TEST(test_suggested_names_endpoint);
  // quiet sessions + timers
  RUN_TEST(test_quiet_session_shows_no_news);
  RUN_TEST(test_quiet_is_wrap_safe_and_not_fooled_by_an_earlier_now);
  RUN_TEST(test_elapsed_timer_counts_across_uptime_wraparound);
  // lightbar + rumble
  RUN_TEST(test_lightbar_follows_the_focused_session);
  RUN_TEST(test_rumble_tells_allow_deny_and_stop_apart);
  // pair controller + power-on window
  RUN_TEST(test_pair_app_searches_only_while_open);
  RUN_TEST(test_circle_while_forget_is_armed_leaves_without_forgetting);
  RUN_TEST(test_leaving_pair_controller_any_way_turns_the_search_off);
  RUN_TEST(test_power_on_pairing_window);
  RUN_TEST(test_skipping_the_countdown_keeps_searching_until_time_is_up);
  RUN_TEST(test_pairing_window_across_uptime_wraparound);
  // apps
  RUN_TEST(test_snake_from_the_menu_plays_pauses_and_crashes);
  RUN_TEST(test_snake_only_moves_while_on_screen);
  RUN_TEST(test_options_pauses_and_resumes_snake);
  RUN_TEST(test_game_pauses_when_a_prompt_takes_the_screen);
  RUN_TEST(test_lander_from_the_menu_flies_pauses_and_comes_back);
  RUN_TEST(test_lander_crash_rumbles_and_game_over_restarts_from_the_menu);
  RUN_TEST(test_lander_holds_thrust_from_the_real_controller);
  RUN_TEST(test_lander_shows_the_bang_when_a_prompt_waits);
  RUN_TEST(test_about_pages_through_this_unit_and_back_to_the_menu);
  RUN_TEST(test_about_without_device_facts_shows_dashes);
  RUN_TEST(test_tidbyt_name_rules);
  RUN_TEST(test_dustrun_from_the_menu_races_pauses_and_comes_back);
  RUN_TEST(test_dustrun_pauses_when_a_prompt_or_ps_takes_the_screen);
  RUN_TEST(test_dustrun_drives_from_the_held_controller_and_rumbles_on_a_hit);
  RUN_TEST(test_dustrun_time_up_rumbles_and_the_menu_starts_a_new_race);
  RUN_TEST(test_dustrun_shows_the_bang_when_a_prompt_waits_and_switch_labels);
  RUN_TEST(test_prism_from_the_menu_plays_pauses_and_comes_back);
  RUN_TEST(test_prism_pauses_when_a_prompt_or_ps_takes_the_screen);
  RUN_TEST(test_digdash_from_the_menu_plays_pauses_and_comes_back);
  RUN_TEST(test_digdash_pauses_when_a_prompt_or_ps_takes_the_screen);
  RUN_TEST(test_puck_duel_two_players_and_player2_reaches_only_the_game);
  RUN_TEST(test_prism_fires_on_the_held_switch_a_and_buzzes_at_game_over);
  RUN_TEST(test_prism_is_playable_from_the_web_remote_hold);
  RUN_TEST(test_network_row_opens_the_network_level);
  RUN_TEST(test_wifi_off_and_on_from_the_tidbyt);
  RUN_TEST(test_forget_wifi_asks_first);
  RUN_TEST(test_set_up_wifi_from_the_network_menu);
  RUN_TEST(test_mode_strings_say_who_can_connect);
  RUN_TEST(test_unit_name_shows_where_two_tidbyts_could_be_confused);
  // goldens
  RUN_TEST(test_no_controller_screens_point_at_the_web_remote);
  RUN_TEST(test_web_remote_presses_and_holds);
  RUN_TEST(test_golden_home_permission_question_menu);
  RUN_TEST(test_golden_next_quick_replies_edits_focus);
  RUN_TEST(test_exit_plan_mode_allow_echoes_the_whole_plan);
  RUN_TEST(test_exit_plan_mode_always_and_menu_mode_ride_along);
  RUN_TEST(test_other_tools_never_get_an_updated_input);
  RUN_TEST(test_exit_plan_mode_too_long_to_echo_goes_to_the_terminal);
  RUN_TEST(test_stop_failure_leaves_thinking_and_shows_the_error_briefly);
  RUN_TEST(test_stop_failure_error_timer_survives_the_clock_wrap);
  RUN_TEST(test_stop_failure_reports_a_pending_stop_as_too_late);
  RUN_TEST(test_subagents_are_counted_by_id_and_internal_agents_ignored);
  RUN_TEST(test_subagent_table_overflow_and_end_of_turn_reset);
  RUN_TEST(test_tool_failure_and_auto_denial_say_what_happened);
  RUN_TEST(test_terminal_notifications_mark_the_session_needs_you);
  RUN_TEST(test_notification_never_overrides_a_parked_prompt);
  RUN_TEST(test_clear_hands_the_focus_word_to_the_next_session);
  RUN_TEST(test_compaction_session_start_keeps_the_turn_going);
  RUN_TEST(test_background_tasks_are_kept_by_name);
  RUN_TEST(test_wifi_setup_closes_by_itself_so_the_controller_comes_back);
  RUN_TEST(test_wifi_setup_keeps_the_controller_and_square_turns_it_off);
  RUN_TEST(test_choose_wifi_and_type_the_password_on_the_tidbyt);
  RUN_TEST(test_choose_an_open_network_joins_without_a_keyboard_and_leaving_wipes);
  return UNITY_END();
}
