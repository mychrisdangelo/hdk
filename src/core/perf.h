#pragma once
// Frame-time histogram: how long each pass of the shell loop took (events + tick + render + push), in fixed
// buckets so the percentiles cost no memory or sorting. p50 / p99 / max per health window (1 s on the device), plus
// since-boot counters of frames over the 25 ms budget. A slow p99 with a normal p50 = stalls (cache misses on
// PSRAM / flash, a mutex, a flash write); a slow p50 = too much work per frame.
#include <stdbool.h>
#include <stdint.h>

#define PERF_BUCKETS 14
#define PERF_BUDGET_US 25000u  // one frame slot (FRAME_MS)

typedef struct {
  uint32_t n[PERF_BUCKETS];  // this window
  uint32_t count, max_us;    // this window
  uint32_t total, over_budget, worst_us;  // since boot
} perf_hist_t;

typedef struct {
  uint32_t count, p50_us, p99_us, max_us;  // p50 / p99 = the upper edge of their bucket (0 = no samples)
  uint32_t total, over_budget, worst_us;
} perf_summary_t;

void perf_reset(perf_hist_t* h);                     // everything, since-boot counters too
void perf_add(perf_hist_t* h, uint32_t us);
void perf_window(perf_hist_t* h, perf_summary_t* out);  // read this window's numbers, then start a new window
uint32_t perf_bucket_edge_us(int i);                 // upper edge of bucket i (the last is open-ended: UINT32_MAX)
