// The effects contract (core/fx.h): constructors, a full list, and fx_free.
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "core/fx.h"

static fx_list_t fx;
void setUp(void) { fx.n = 0; }
void tearDown(void) { fx_free(&fx); }

static char* dup(const char* s) {
  char* p = malloc(strlen(s) + 1);
  strcpy(p, s);
  return p;
}

static void test_constructors_fill_their_fields(void) {
  fx_reply_json(&fx, 7, 200, dup("{}"));
  fx_pad(&fx, 0x112233, 50);
  fx_bt_pair(&fx, true);
  fx_pad_layout(&fx, 2, 1);
  fx_wifi(&fx, WIFI_JOIN, "HomeNet", "secret123");
  TEST_ASSERT_EQUAL_INT(5, fx.n);
  TEST_ASSERT_EQUAL(FX_REPLY, fx.v[0].kind);
  TEST_ASSERT_EQUAL_STRING("application/json", fx.v[0].content_type);
  TEST_ASSERT_EQUAL_UINT(2, fx.v[0].body_len);
  TEST_ASSERT_EQUAL_UINT8(0x11, fx.v[1].r);
  TEST_ASSERT_EQUAL_UINT8(0x33, fx.v[1].b);
  TEST_ASSERT_EQUAL_UINT16(1, fx.v[2].rumble_ms);
  TEST_ASSERT_EQUAL_UINT8(2, fx.v[3].pad_kind);
  TEST_ASSERT_EQUAL_STRING("HomeNet", fx.v[4].ssid);
  TEST_ASSERT_EQUAL_STRING("secret123", fx.v[4].body);
}

static void test_a_full_list_drops_and_frees_extra_replies(void) {
  for (int i = 0; i < FX_MAX; i++) fx_pad(&fx, 0, 0);
  fx_reply_json(&fx, 9, 200, dup("{\"x\":1}"));  // dropped: its body is freed, not leaked
  fx_clients_save(&fx);
  TEST_ASSERT_EQUAL_INT(FX_MAX, fx.n);
  for (int i = 0; i < fx.n; i++) TEST_ASSERT_EQUAL(FX_PAD, fx.v[i].kind);
}

static void test_fx_free_empties_the_list(void) {
  fx_push_reply(&fx, 1, 200, "text/html", dup("<p>"), 3);
  TEST_ASSERT_EQUAL_STRING("text/html", fx.v[0].content_type);
  fx_free(&fx);
  TEST_ASSERT_EQUAL_INT(0, fx.n);
  fx_free(&fx);  // twice is harmless
  TEST_ASSERT_EQUAL_INT(0, fx.n);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_constructors_fill_their_fields);
  RUN_TEST(test_a_full_list_drops_and_frees_extra_replies);
  RUN_TEST(test_fx_free_empties_the_list);
  return UNITY_END();
}
