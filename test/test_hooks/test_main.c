// Hook JSON parsing + reply JSON (the Claude Code contract).
#include <cJSON.h>
#include <string.h>
#include <unity.h>

#include "../fixture.h"
#include "core/hooks.h"

void setUp(void) {}
void tearDown(void) {}

static hook_t parse(const char* name) {
  size_t n;
  char* body = fixture(name, &n);
  hook_t h;
  const char* err = NULL;
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, hook_parse(body, n, &h, &err), err ? err : "");
  free(body);
  return h;
}

static void test_parse_common_fields(void) {
  hook_t h = parse("pre_tool_use_bash");
  TEST_ASSERT_EQUAL(HOOK_PRE_TOOL_USE, h.kind);
  TEST_ASSERT_EQUAL_STRING("abc12345-0000-4000-8000-000000000001", h.session_id);
  TEST_ASSERT_EQUAL_STRING("hdk", h.cwd_base);
  TEST_ASSERT_EQUAL_STRING("Bash", h.tool_name);
  TEST_ASSERT_EQUAL_STRING("pio test -e native", h.detail);
  TEST_ASSERT_NOT_NULL(h.tool_input_json);
  hook_free(&h);
}

static void test_parse_details_per_event(void) {
  hook_t h = parse("user_prompt_submit");
  TEST_ASSERT_EQUAL_STRING("run the unit tests and fix anything that fails", h.detail);
  hook_free(&h);
  h = parse("stop");
  TEST_ASSERT_EQUAL(HOOK_STOP, h.kind);
  TEST_ASSERT_EQUAL_STRING_LEN("All 6 tests pass.", h.detail, 17);
  hook_free(&h);
  h = parse("notification_idle");
  TEST_ASSERT_EQUAL_STRING("idle_prompt", h.notification_type);
  hook_free(&h);
}

static void test_parse_permission_keeps_suggestions(void) {
  hook_t h = parse("permission_request_bash");
  TEST_ASSERT_EQUAL(HOOK_PERMISSION_REQUEST, h.kind);
  TEST_ASSERT_NOT_NULL(h.suggestions_json);
  TEST_ASSERT_NOT_NULL(strstr(h.suggestions_json, "addRules"));
  hook_free(&h);
}

static void test_parse_ask_user_question(void) {
  hook_t h = parse("pre_tool_use_ask");
  TEST_ASSERT_EQUAL_INT(2, h.n_questions);
  TEST_ASSERT_EQUAL_STRING("Framework", h.questions[0].header);
  TEST_ASSERT_FALSE(h.questions[0].multi);
  TEST_ASSERT_EQUAL_INT(3, h.questions[0].n_options);
  TEST_ASSERT_EQUAL_STRING("Svelte", h.questions[0].options[2]);
  TEST_ASSERT_TRUE(h.questions[1].multi);
  hook_free(&h);
}

static void test_parse_rejects_garbage(void) {
  hook_t h;
  const char* err = NULL;
  TEST_ASSERT_NOT_EQUAL(0, hook_parse("not json", 8, &h, &err));
  TEST_ASSERT_EQUAL_STRING("invalid JSON", err);
  TEST_ASSERT_NOT_EQUAL(0, hook_parse("{\"session_id\":\"x\"}", 18, &h, &err));
  TEST_ASSERT_EQUAL_STRING("missing hook_event_name", err);
}

static cJSON* decision(const char* body) {
  cJSON* root = cJSON_Parse(body);
  TEST_ASSERT_NOT_NULL(root);
  return root;
}

static void test_reply_allow_and_always(void) {
  char* s = hook_reply_permission_allow(NULL);
  cJSON* r = decision(s);
  cJSON* hso = cJSON_GetObjectItem(r, "hookSpecificOutput");
  TEST_ASSERT_EQUAL_STRING("PermissionRequest", cJSON_GetObjectItem(hso, "hookEventName")->valuestring);
  cJSON* d = cJSON_GetObjectItem(hso, "decision");
  TEST_ASSERT_EQUAL_STRING("allow", cJSON_GetObjectItem(d, "behavior")->valuestring);
  TEST_ASSERT_NULL(cJSON_GetObjectItem(d, "updatedPermissions"));
  cJSON_Delete(r);
  free(s);
  s = hook_reply_permission_allow("[{\"type\":\"addRules\"}]");
  r = decision(s);
  d = cJSON_GetObjectItem(cJSON_GetObjectItem(r, "hookSpecificOutput"), "decision");
  TEST_ASSERT_TRUE(cJSON_IsArray(cJSON_GetObjectItem(d, "updatedPermissions")));
  cJSON_Delete(r);
  free(s);
}

// MODE from the PS menu rides on the next YES: a setMode update after Claude Code's own suggestions.
static void test_reply_allow_with_mode_appends_set_mode(void) {
  char* s = hook_reply_permission_allow_mode("[{\"type\":\"addRules\"}]", "plan");
  cJSON* r = decision(s);
  cJSON* ups = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(r, "hookSpecificOutput"), "decision"),
                                   "updatedPermissions");
  TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(ups));
  cJSON* m = cJSON_GetArrayItem(ups, 1);
  TEST_ASSERT_EQUAL_STRING("setMode", cJSON_GetObjectItem(m, "type")->valuestring);
  TEST_ASSERT_EQUAL_STRING("plan", cJSON_GetObjectItem(m, "mode")->valuestring);
  TEST_ASSERT_EQUAL_STRING("session", cJSON_GetObjectItem(m, "destination")->valuestring);
  cJSON_Delete(r);
  free(s);
  s = hook_reply_permission_allow_mode(NULL, "acceptEdits");  // no suggestions: just the mode
  r = decision(s);
  ups = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(r, "hookSpecificOutput"), "decision"),
                            "updatedPermissions");
  TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(ups));
  cJSON_Delete(r);
  free(s);
  s = hook_reply_permission_allow_mode("not json", "plan");  // garbage suggestions: still a valid allow + mode
  r = decision(s);
  TEST_ASSERT_NOT_NULL(r);
  cJSON_Delete(r);
  free(s);
  s = hook_reply_permission_allow_mode(NULL, "");  // no mode: a plain allow
  TEST_ASSERT_NULL(strstr(s, "updatedPermissions"));
  free(s);
}

static void test_reply_deny_has_message(void) {
  char* s = hook_reply_permission_deny("nope", false);
  cJSON* r = decision(s);
  cJSON* d = cJSON_GetObjectItem(cJSON_GetObjectItem(r, "hookSpecificOutput"), "decision");
  TEST_ASSERT_EQUAL_STRING("deny", cJSON_GetObjectItem(d, "behavior")->valuestring);
  TEST_ASSERT_EQUAL_STRING("nope", cJSON_GetObjectItem(d, "message")->valuestring);
  cJSON_Delete(r);
  free(s);
}

static void test_reply_question_echoes_input_with_answers(void) {
  hook_t h = parse("pre_tool_use_ask");
  const char* answers[] = {"Vue", "Tests, CI"};
  char* s = hook_reply_question(h.tool_input_json, answers, 2);
  cJSON* r = decision(s);
  cJSON* hso = cJSON_GetObjectItem(r, "hookSpecificOutput");
  TEST_ASSERT_EQUAL_STRING("PreToolUse", cJSON_GetObjectItem(hso, "hookEventName")->valuestring);
  TEST_ASSERT_EQUAL_STRING("allow", cJSON_GetObjectItem(hso, "permissionDecision")->valuestring);
  cJSON* in = cJSON_GetObjectItem(hso, "updatedInput");
  TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(cJSON_GetObjectItem(in, "questions")));  // original kept
  cJSON* ans = cJSON_GetObjectItem(in, "answers");
  TEST_ASSERT_EQUAL_STRING("Vue", cJSON_GetObjectItem(ans, "Which framework should the dashboard use?")->valuestring);
  TEST_ASSERT_EQUAL_STRING("Tests, CI", cJSON_GetObjectItem(ans, "Which extras do you want?")->valuestring);
  cJSON_Delete(r);
  free(s);
  hook_free(&h);
}

static void test_parse_mode_and_background_tasks(void) {
  hook_t h;
  const char* err;
  size_t n;
  char* b = fixture("real/cc-2.1.337-print/002-PreToolUse", &n);
  TEST_ASSERT_EQUAL_INT(0, hook_parse(b, n, &h, &err));
  TEST_ASSERT_EQUAL_STRING("default", h.permission_mode);  // recorded from a real -p session
  TEST_ASSERT_EQUAL_INT(-1, h.background_tasks);           // only Stop reports them
  hook_free(&h);
  free(b);
  b = fixture("real/cc-2.1.337-print/005-Stop", &n);
  TEST_ASSERT_EQUAL_INT(0, hook_parse(b, n, &h, &err));
  TEST_ASSERT_EQUAL_INT(0, h.background_tasks);  // real: "background_tasks": []
  hook_free(&h);
  free(b);
  b = fixture("stop", &n);
  TEST_ASSERT_EQUAL_INT(0, hook_parse(b, n, &h, &err));
  TEST_ASSERT_EQUAL_STRING("auto", h.permission_mode);
  TEST_ASSERT_EQUAL_INT(2, h.background_tasks);
  hook_free(&h);
  free(b);
}

static hook_t parse_str(const char* body) {
  hook_t h;
  const char* err = NULL;
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, hook_parse(body, strlen(body), &h, &err), err ? err : "");
  return h;
}

static void test_parse_summary_only_when_it_adds_something(void) {
  hook_t h = parse_str("{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s\",\"tool_name\":\"Bash\","
                       "\"tool_input\":{\"command\":\"ls\",\"description\":\"ls\"}}");
  TEST_ASSERT_EQUAL_STRING("ls", h.detail);
  TEST_ASSERT_EQUAL_STRING("", h.summary);  // same as the command: nothing to add
  hook_free(&h);
  h = parse_str("{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s\",\"tool_name\":\"Write\","
                "\"tool_input\":{\"file_path\":\"/a/b/notes.txt\",\"content\":\"x\"}}");
  TEST_ASSERT_EQUAL_STRING("notes.txt", h.detail);  // file paths: the basename is what fits
  hook_free(&h);
  h = parse_str("{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s\",\"tool_name\":\"mcp__x__y\","
                "\"tool_input\":{\"n\":1,\"weird_key\":\"first string wins\"}}");
  TEST_ASSERT_EQUAL_STRING("first string wins", h.detail);  // unknown tools: first string field
  hook_free(&h);
}

static void test_parse_caps_questions_options_and_lengths(void) {
  char body[4096] = "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s\",\"tool_name\":\"AskUserQuestion\","
                    "\"tool_input\":{\"questions\":[";
  for (int q = 0; q < 6; q++) {
    strcat(body, q ? ",{" : "{");
    strcat(body, "\"question\":\"Q?\",\"header\":\"a header much longer than the screen\",\"options\":[");
    for (int o = 0; o < 6; o++)
      strcat(body, o ? ",{\"label\":\"an option label that is far too long for the display\"}" : "{\"label\":\"A\"}");
    strcat(body, "]}");
  }
  strcat(body, "]}}");
  hook_t h = parse_str(body);
  TEST_ASSERT_EQUAL_INT(HOOK_MAX_QUESTIONS, h.n_questions);
  TEST_ASSERT_EQUAL_INT(HOOK_MAX_OPTIONS, h.questions[3].n_options);
  TEST_ASSERT_EQUAL_INT(sizeof(h.questions[0].header) - 1, strlen(h.questions[0].header));
  TEST_ASSERT_EQUAL_INT(sizeof(h.questions[0].options[1]) - 1, strlen(h.questions[0].options[1]));
  hook_free(&h);
}

static void test_reply_question_keeps_quotes_and_unicode_intact(void) {
  const char* input = "{\"questions\":[{\"question\":\"Say \\\"hi\\\" \\u2014 \\u00fcn\\u00efcode?\",\"options\":[]}],"
                      "\"answers\":{\"stale\":\"x\"}}";
  const char* answers[] = {"a \"b\" \\ c"};
  char* s = hook_reply_question(input, answers, 1);
  cJSON* r = cJSON_Parse(s);
  TEST_ASSERT_NOT_NULL(r);
  cJSON* ans = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(r, "hookSpecificOutput"), "updatedInput"), "answers");
  TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(ans));  // stale answers from the input are replaced
  TEST_ASSERT_EQUAL_STRING("a \"b\" \\ c", cJSON_GetObjectItem(ans, "Say \"hi\" \xe2\x80\x94 \xc3\xbc" "n\xc3\xaf" "code?")->valuestring);
  cJSON_Delete(r);
  free(s);
  TEST_ASSERT_NULL(hook_reply_question("{not json", answers, 1));  // caller falls back to {}
}

static void test_reply_stop_and_continue_shapes(void) {
  char* s = hook_reply_stop(HOOK_POST_TOOL_USE, "why");
  cJSON* r = cJSON_Parse(s);
  TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(r, "continue")));
  TEST_ASSERT_EQUAL_STRING("why", cJSON_GetObjectItem(r, "stopReason")->valuestring);
  TEST_ASSERT_NULL(cJSON_GetObjectItem(r, "hookSpecificOutput"));  // only PreToolUse also denies the tool
  cJSON_Delete(r);
  free(s);
  s = hook_reply_continue("Run the \"tests\"");
  r = cJSON_Parse(s);
  TEST_ASSERT_EQUAL_STRING("block", cJSON_GetObjectItem(r, "decision")->valuestring);
  TEST_ASSERT_EQUAL_STRING("Run the \"tests\"", cJSON_GetObjectItem(r, "reason")->valuestring);
  cJSON_Delete(r);
  free(s);
  s = hook_reply_permission_deny(NULL, true);
  TEST_ASSERT_NOT_NULL(strstr(s, "\"interrupt\":true"));
  TEST_ASSERT_NOT_NULL(strstr(s, "\"message\":"));  // always says why
  free(s);
  s = hook_reply_permission_allow("[not json");  // a broken rule never blocks the allow
  TEST_ASSERT_NOT_NULL(strstr(s, "\"behavior\":\"allow\""));
  TEST_ASSERT_NULL(strstr(s, "updatedPermissions"));
  free(s);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_parse_summary_only_when_it_adds_something);
  RUN_TEST(test_parse_caps_questions_options_and_lengths);
  RUN_TEST(test_reply_question_keeps_quotes_and_unicode_intact);
  RUN_TEST(test_reply_stop_and_continue_shapes);
  RUN_TEST(test_parse_common_fields);
  RUN_TEST(test_parse_details_per_event);
  RUN_TEST(test_parse_permission_keeps_suggestions);
  RUN_TEST(test_parse_ask_user_question);
  RUN_TEST(test_parse_rejects_garbage);
  RUN_TEST(test_parse_mode_and_background_tasks);
  RUN_TEST(test_reply_allow_and_always);
  RUN_TEST(test_reply_allow_with_mode_appends_set_mode);
  RUN_TEST(test_reply_deny_has_message);
  RUN_TEST(test_reply_question_echoes_input_with_answers);
  return UNITY_END();
}
