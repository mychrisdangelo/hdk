// Tether codec: round trips, log interleaving, corruption → rejected (never acted on).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "core/tether.h"

#define MAXL 128
static char lines[MAXL][TETHER_LINE_MAX + 1];
static int nlines;
static tether_rx_t rx;

static void collect(void* ctx, const char* line, size_t len) {
  (void)ctx;
  TEST_ASSERT_TRUE(len <= TETHER_LINE_MAX);
  TEST_ASSERT_EQUAL_CHAR('\n', line[len - 1]);
  TEST_ASSERT_TRUE(nlines < MAXL);
  memcpy(lines[nlines], line, len - 1);
  lines[nlines][len - 1] = 0;
  nlines++;
}

void setUp(void) {
  nlines = 0;
  tether_rx_init(&rx, 64 * 1024);
}
void tearDown(void) { tether_rx_free(&rx); }

static tether_ev_t feed(const char* l) { return tether_rx_line(&rx, l, strlen(l), 0); }

static tether_ev_t feed_all(void) {
  tether_ev_t ev = {.kind = TEV_NONE};
  for (int i = 0; i < nlines; i++) {
    ev = feed(lines[i]);
    if (i + 1 < nlines) TEST_ASSERT_EQUAL_MESSAGE(TEV_NONE, ev.kind, ev.text);
  }
  return ev;
}

static void test_crc32_matches_zlib(void) {
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926, tether_crc32("123456789", 9));  // the CRC-32 check value
  TEST_ASSERT_EQUAL_HEX32(0, tether_crc32("", 0));
}

static void test_base64_round_trip_and_strictness(void) {
  uint8_t in[7] = {0, 1, 2, 250, 251, 252, 253}, out[8];
  char enc[16];
  for (size_t n = 0; n <= 7; n++) {
    size_t e = b64_encode(in, n, enc);
    TEST_ASSERT_EQUAL_INT((int)n, b64_decode(enc, e, out, sizeof(out)));
    if (n) TEST_ASSERT_EQUAL_MEMORY(in, out, n);
  }
  TEST_ASSERT_EQUAL_INT(-1, b64_decode("QUJD!A==", 8, out, sizeof(out)));
  TEST_ASSERT_EQUAL_INT(-1, b64_decode("QUJ", 3, out, sizeof(out)));
  TEST_ASSERT_EQUAL_INT(-1, b64_decode("QU=D", 4, out, sizeof(out)));
}

static void test_round_trip_multi_chunk(void) {
  static char msg[1000];
  for (int i = 0; i < 1000; i++) msg[i] = (char)('a' + i % 26);
  int n = tether_encode('Q', 7, msg, sizeof(msg), collect, NULL);
  TEST_ASSERT_EQUAL_INT(6, n);  // 1000 / 192 → 6 chunks
  tether_ev_t ev = feed_all();
  TEST_ASSERT_EQUAL(TEV_MSG, ev.kind);
  TEST_ASSERT_EQUAL_CHAR('Q', ev.msg_kind);
  TEST_ASSERT_EQUAL_UINT32(7, ev.tag);
  TEST_ASSERT_EQUAL_size_t(1000, ev.len);
  TEST_ASSERT_EQUAL_MEMORY(msg, ev.data, 1000);
  TEST_ASSERT_EQUAL_CHAR(0, ev.data[1000]);
  free(ev.data);
}

static void test_empty_message(void) {
  tether_encode('A', 3, "", 0, collect, NULL);
  TEST_ASSERT_EQUAL_INT(1, nlines);
  tether_ev_t ev = feed_all();
  TEST_ASSERT_EQUAL(TEV_MSG, ev.kind);
  TEST_ASSERT_EQUAL_size_t(0, ev.len);
  free(ev.data);
}

static void test_logs_between_and_before_lines_are_ignored(void) {
  tether_encode('A', 9, "200 application/json\n{}", 23, collect, NULL);
  TEST_ASSERT_EQUAL(TEV_NONE, feed("I (1234) pad: press buttons=0x0001").kind);
  TEST_ASSERT_EQUAL(TEV_NONE, feed("").kind);
  // a log fragment without newline glued in front of our line
  char glued[TETHER_LINE_MAX + 40];
  snprintf(glued, sizeof(glued), "W (99) bt: partial%s", lines[0]);
  tether_ev_t ev = feed(glued);
  TEST_ASSERT_EQUAL(TEV_MSG, ev.kind);
  TEST_ASSERT_EQUAL_STRING("200 application/json\n{}", (char*)ev.data);
  free(ev.data);
}

static void test_interleaved_tags_reassemble_independently(void) {
  static char a[500], b[400];
  memset(a, 'A', sizeof(a));
  memset(b, 'B', sizeof(b));
  tether_encode('Q', 1, a, sizeof(a), collect, NULL);  // lines 0..2
  tether_encode('Q', 2, b, sizeof(b), collect, NULL);  // lines 3..5
  int order[] = {0, 3, 1, 4, 2, 5};
  int done = 0;
  for (int i = 0; i < 6; i++) {
    tether_ev_t ev = feed(lines[order[i]]);
    if (ev.kind == TEV_MSG) {
      TEST_ASSERT_EQUAL_size_t(ev.tag == 1 ? 500 : 400, ev.len);
      done++;
      free(ev.data);
    }
  }
  TEST_ASSERT_EQUAL_INT(2, done);
}

static void test_corruption_is_detected(void) {
  static char msg[400];
  memset(msg, 'x', sizeof(msg));
  tether_encode('Q', 5, msg, sizeof(msg), collect, NULL);
  // flip one base64 char in the middle chunk (still valid base64 → only CRC can catch it)
  char* p = strrchr(lines[1], ' ') + 10;
  *p = *p == 'A' ? 'B' : 'A';
  tether_ev_t ev = feed_all();
  TEST_ASSERT_EQUAL(TEV_BAD, ev.kind);
  TEST_ASSERT_EQUAL_STRING("crc mismatch", ev.text);
  TEST_ASSERT_EQUAL_UINT32(5, ev.tag);
}

static void test_lost_line_is_detected(void) {
  static char msg[600];
  memset(msg, 'y', sizeof(msg));
  tether_encode('Q', 6, msg, sizeof(msg), collect, NULL);
  feed(lines[0]);
  tether_ev_t ev = feed(lines[2]);  // line 1 lost
  TEST_ASSERT_EQUAL(TEV_BAD, ev.kind);
  TEST_ASSERT_EQUAL_UINT32(6, ev.tag);
}

static void test_truncated_line_is_detected(void) {
  static char msg[300];
  memset(msg, 'z', sizeof(msg));
  tether_encode('Q', 8, msg, sizeof(msg), collect, NULL);
  lines[0][strlen(lines[0]) - 7] = 0;  // a log line cut ours short
  TEST_ASSERT_EQUAL(TEV_BAD, feed(lines[0]).kind);
}

static void test_control_lines(void) {
  TEST_ASSERT_EQUAL(TEV_RESET, feed("@TB1 R").kind);
  tether_ev_t c = feed("@TB1 C 42");
  TEST_ASSERT_EQUAL(TEV_CLOSE, c.kind);
  TEST_ASSERT_EQUAL_UINT32(42, c.tag);
  tether_ev_t h = feed("@TB1 HELLO 1 9f3a\r");
  TEST_ASSERT_EQUAL(TEV_HELLO, h.kind);
  TEST_ASSERT_EQUAL_STRING("1 9f3a", h.text);
  tether_ev_t e = feed("@TB1 E 7 too big");
  TEST_ASSERT_EQUAL(TEV_ERROR, e.kind);
  TEST_ASSERT_EQUAL_STRING("too big", e.text);
}

static void test_oversized_message_rejected_without_allocating(void) {
  tether_rx_t small;
  tether_rx_init(&small, 1000);
  const char* l = "@TB1 Q 1 0 100 00000000 QUJD";  // 100 chunks = 19KB > 1000
  tether_ev_t ev = tether_rx_line(&small, l, strlen(l), 0);
  TEST_ASSERT_EQUAL(TEV_BAD, ev.kind);
  TEST_ASSERT_EQUAL_UINT32(1, ev.tag);
  tether_rx_free(&small);
}

static void test_request_split(void) {
  char m[] = "POST /hooks/decide mac-a -\n{\"a\":1}";
  char *method, *path, *host, *token;
  int off = tether_req_split(m, strlen(m), &method, &path, &host, &token);
  TEST_ASSERT_EQUAL_STRING("POST", method);
  TEST_ASSERT_EQUAL_STRING("/hooks/decide", path);
  TEST_ASSERT_EQUAL_STRING("mac-a", host);
  TEST_ASSERT_NULL(token);
  TEST_ASSERT_EQUAL_STRING("{\"a\":1}", m + off);
  char bad[] = "GET /x\n";
  TEST_ASSERT_EQUAL_INT(-1, tether_req_split(bad, strlen(bad), &method, &path, &host, &token));
}

// "!POST" = relayed by the bridge from another machine: stripped, reported, never trusted. Plain methods untouched.
static void test_relayed_marker(void) {
  char m1[] = "!POST /api/v1/answer - -\n{}";
  char *method, *path, *host, *token;
  TEST_ASSERT_TRUE(tether_req_split(m1, strlen(m1), &method, &path, &host, &token) > 0);
  TEST_ASSERT_TRUE(tether_req_relayed(&method));
  TEST_ASSERT_EQUAL_STRING("POST", method);
  char m2[] = "POST /api/v1/answer - -\n{}";
  TEST_ASSERT_TRUE(tether_req_split(m2, strlen(m2), &method, &path, &host, &token) > 0);
  TEST_ASSERT_FALSE(tether_req_relayed(&method));
  TEST_ASSERT_EQUAL_STRING("POST", method);
  TEST_ASSERT_FALSE(tether_req_relayed(NULL));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_crc32_matches_zlib);
  RUN_TEST(test_base64_round_trip_and_strictness);
  RUN_TEST(test_round_trip_multi_chunk);
  RUN_TEST(test_empty_message);
  RUN_TEST(test_logs_between_and_before_lines_are_ignored);
  RUN_TEST(test_interleaved_tags_reassemble_independently);
  RUN_TEST(test_corruption_is_detected);
  RUN_TEST(test_lost_line_is_detected);
  RUN_TEST(test_truncated_line_is_detected);
  RUN_TEST(test_control_lines);
  RUN_TEST(test_oversized_message_rejected_without_allocating);
  RUN_TEST(test_request_split);
  RUN_TEST(test_relayed_marker);
  return UNITY_END();
}
