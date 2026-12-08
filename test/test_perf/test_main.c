#include <unity.h>

#include "core/perf.h"

static perf_hist_t h;
void setUp(void) { perf_reset(&h); }
void tearDown(void) {}

static void test_an_empty_window_reads_zero(void) {
  perf_summary_t s;
  perf_window(&h, &s);
  TEST_ASSERT_EQUAL_UINT32(0, s.count);
  TEST_ASSERT_EQUAL_UINT32(0, s.p50_us);
  TEST_ASSERT_EQUAL_UINT32(0, s.p99_us);
}

static void test_percentiles_are_bucket_upper_edges(void) {
  for (int i = 0; i < 98; i++) perf_add(&h, 700);  // 98 frames in the 500..1000 bucket
  perf_add(&h, 2500);                              // 1 in 2000..3000
  perf_add(&h, 9000);                              // 1 in 8000..12000
  perf_summary_t s;
  perf_window(&h, &s);
  TEST_ASSERT_EQUAL_UINT32(100, s.count);
  TEST_ASSERT_EQUAL_UINT32(1000, s.p50_us);
  TEST_ASSERT_EQUAL_UINT32(3000, s.p99_us);  // the 99th of 100 sorted samples
  TEST_ASSERT_EQUAL_UINT32(9000, s.max_us);
}

static void test_a_window_resets_but_since_boot_counters_stay(void) {
  perf_add(&h, 30000);  // over the 25 ms budget
  perf_add(&h, 100);
  perf_summary_t s;
  perf_window(&h, &s);
  TEST_ASSERT_EQUAL_UINT32(1, s.over_budget);
  perf_add(&h, 200);
  perf_window(&h, &s);
  TEST_ASSERT_EQUAL_UINT32(1, s.count);
  TEST_ASSERT_EQUAL_UINT32(200, s.max_us);
  TEST_ASSERT_EQUAL_UINT32(3, s.total);
  TEST_ASSERT_EQUAL_UINT32(1, s.over_budget);
  TEST_ASSERT_EQUAL_UINT32(30000, s.worst_us);
}

static void test_the_open_bucket_reports_the_real_max(void) {
  perf_add(&h, 400000);  // a 0.4 s stall (a flash write, say)
  perf_summary_t s;
  perf_window(&h, &s);
  TEST_ASSERT_EQUAL_UINT32(400000, s.p50_us);
  TEST_ASSERT_EQUAL_UINT32(400000, s.p99_us);
}

static void test_edges_go_up(void) {
  for (int i = 1; i < PERF_BUCKETS; i++) TEST_ASSERT_TRUE(perf_bucket_edge_us(i) > perf_bucket_edge_us(i - 1));
  TEST_ASSERT_EQUAL_UINT32(PERF_BUDGET_US, perf_bucket_edge_us(10));  // a bucket ends exactly at the budget
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_an_empty_window_reads_zero);
  RUN_TEST(test_percentiles_are_bucket_upper_edges);
  RUN_TEST(test_a_window_resets_but_since_boot_counters_stay);
  RUN_TEST(test_the_open_bucket_reports_the_real_max);
  RUN_TEST(test_edges_go_up);
  return UNITY_END();
}
