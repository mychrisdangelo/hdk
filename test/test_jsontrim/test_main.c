// core/jsontrim: in-place trimming of long JSON strings (device-side twin of bridge.py compact()).
#include <cJSON.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "core/jsontrim.h"

void setUp(void) {}
void tearDown(void) {}

static char* make_doc(const char* key, char fill, size_t n, const char* extra) {
  size_t cap = n + 256;
  char* b = malloc(cap);
  int h = snprintf(b, cap, "{\"session_id\":\"abc\",\"%s\":\"", key);
  memset(b + h, fill, n);
  snprintf(b + h + n, cap - h - n, "\"%s}", extra ? extra : "");
  return b;
}

static void test_short_strings_untouched(void) {
  char b[] = "{\"a\":\"hello\",\"b\":[1,2,\"x\\\"y\"],\"c\":null}";
  char want[sizeof(b)];
  memcpy(want, b, sizeof(b));
  jsontrim_stats_t st;
  size_t n = json_trim_long_strings(b, strlen(b), 16, &st);
  TEST_ASSERT_EQUAL_size_t(strlen(want), n);
  TEST_ASSERT_EQUAL_STRING(want, b);
  TEST_ASSERT_EQUAL_size_t(0, st.strings_trimmed);
}

static void test_long_string_is_cut_with_marker_and_stays_valid_json(void) {
  char* b = make_doc("content", 'x', 600000, ",\"tool_name\":\"Write\"");
  size_t len = strlen(b);
  jsontrim_stats_t st;
  size_t n = json_trim_long_strings(b, len, 1024, &st);
  TEST_ASSERT_TRUE(n < 1200);
  TEST_ASSERT_EQUAL_size_t(1, st.strings_trimmed);
  TEST_ASSERT_EQUAL_size_t(len - n, st.bytes_saved);
  cJSON* root = cJSON_ParseWithLength(b, n);
  TEST_ASSERT_NOT_NULL(root);
  const char* c = cJSON_GetObjectItem(root, "content")->valuestring;
  TEST_ASSERT_EQUAL_size_t(1024 + 3 + strlen("[+598976]"), strlen(c));
  TEST_ASSERT_NOT_NULL(strstr(c, "\xe2\x80\xa6[+598976]"));
  TEST_ASSERT_EQUAL_STRING("Write", cJSON_GetObjectItem(root, "tool_name")->valuestring);
  TEST_ASSERT_EQUAL_STRING("abc", cJSON_GetObjectItem(root, "session_id")->valuestring);
  cJSON_Delete(root);
  free(b);
}

static void test_never_splits_escapes_or_utf8(void) {
  // 40 x "é" (6 bytes each) then 40 x "é" (2 bytes each): cuts must land on boundaries
  for (size_t limit = 1; limit < 120; limit++) {
    char b[1024];
    size_t o = (size_t)snprintf(b, sizeof(b), "{\"k\":\"");
    for (int i = 0; i < 40; i++) o += (size_t)snprintf(b + o, sizeof(b) - o, "\\u00e9\\n");
    for (int i = 0; i < 40; i++) o += (size_t)snprintf(b + o, sizeof(b) - o, "\xc3\xa9");
    o += (size_t)snprintf(b + o, sizeof(b) - o, "\"}");
    size_t n = json_trim_long_strings(b, o, limit, NULL);
    cJSON* root = cJSON_ParseWithLength(b, n);
    TEST_ASSERT_NOT_NULL_MESSAGE(root, "trimmed JSON must parse");
    const unsigned char* s = (const unsigned char*)cJSON_GetObjectItem(root, "k")->valuestring;
    for (size_t i = 0; s[i]; i++) {  // valid UTF-8 continuation structure
      if (s[i] >= 0xC0) {
        int cont = s[i] >= 0xE0 ? 2 : 1;
        for (int k = 1; k <= cont; k++) TEST_ASSERT_EQUAL_HEX8(0x80, s[i + k] & 0xC0);
        i += (size_t)cont;
      } else {
        TEST_ASSERT_TRUE(s[i] < 0x80);
      }
    }
    cJSON_Delete(root);
  }
}

static void test_ask_user_question_is_verbatim(void) {
  char* b = make_doc("question", 'q', 5000, ",\"tool_name\":\"AskUserQuestion\"");
  size_t len = strlen(b);
  char* copy = strdup(b);
  TEST_ASSERT_TRUE(hook_body_is_verbatim(b, len));
  TEST_ASSERT_EQUAL_size_t(len, hook_body_compact(b, len, 1024, NULL));
  TEST_ASSERT_EQUAL_STRING(copy, b);
  free(b);
  free(copy);
}

static void test_compact_trims_other_hooks(void) {
  char* b = make_doc("command", 'c', 50000, ",\"tool_name\":\"Bash\"");
  jsontrim_stats_t st;
  size_t n = hook_body_compact(b, strlen(b), 1024, &st);
  TEST_ASSERT_TRUE(n < 1200);
  TEST_ASSERT_EQUAL_size_t(1, st.strings_trimmed);
  TEST_ASSERT_EQUAL_CHAR(0, b[n]);
  free(b);
}

static void test_unterminated_string_copied_through(void) {
  char b[64] = "{\"a\":\"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx";
  size_t len = strlen(b);
  TEST_ASSERT_EQUAL_size_t(len, json_trim_long_strings(b, len, 1, NULL));
}

static void test_exit_plan_mode_is_verbatim_up_to_the_cap(void) {
  char* b = make_doc("plan", 'p', 20000, ",\"tool_name\":\"ExitPlanMode\"");  // a long plan: kept whole
  size_t len = strlen(b);
  char* copy = strdup(b);
  TEST_ASSERT_TRUE(len <= JSONTRIM_VERBATIM_MAX);
  TEST_ASSERT_TRUE(hook_body_is_verbatim(b, len));
  TEST_ASSERT_EQUAL_size_t(len, hook_body_compact(b, len, 1024, NULL));
  TEST_ASSERT_EQUAL_STRING(copy, b);
  free(b);
  free(copy);
  b = make_doc("plan", 'p', JSONTRIM_VERBATIM_MAX + 10, ",\"tool_name\":\"ExitPlanMode\"");  // over: trimmed
  len = strlen(b);
  TEST_ASSERT_FALSE(hook_body_is_verbatim(b, len));
  size_t n = hook_body_compact(b, len, 1024, NULL);
  TEST_ASSERT_TRUE(n < 1200);
  TEST_ASSERT_NOT_NULL(strstr(b, "\xe2\x80\xa6[+"));  // the marker the core looks for (hook_t.input_trimmed)
  free(b);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_short_strings_untouched);
  RUN_TEST(test_long_string_is_cut_with_marker_and_stays_valid_json);
  RUN_TEST(test_never_splits_escapes_or_utf8);
  RUN_TEST(test_ask_user_question_is_verbatim);
  RUN_TEST(test_compact_trims_other_hooks);
  RUN_TEST(test_unterminated_string_copied_through);
  RUN_TEST(test_exit_plan_mode_is_verbatim_up_to_the_cap);
  return UNITY_END();
}
