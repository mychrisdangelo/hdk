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

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_parse_common_fields);
  RUN_TEST(test_parse_details_per_event);
  RUN_TEST(test_parse_permission_keeps_suggestions);
  RUN_TEST(test_parse_ask_user_question);
  RUN_TEST(test_parse_rejects_garbage);
  RUN_TEST(test_parse_mode_and_background_tasks);
  RUN_TEST(test_reply_allow_and_always);
  RUN_TEST(test_reply_deny_has_message);
  RUN_TEST(test_reply_question_echoes_input_with_answers);
  return UNITY_END();
}
