#include "core/perf.h"

#include <string.h>

#include "core/log.h"

static const char* TAG = "perf";

// Upper edges (µs). Fine where frames normally land (well under a few ms), coarse where only "how bad" matters.
static const uint32_t EDGE[PERF_BUCKETS] = {250,  500,   1000,  2000,  3000,  4000,   6000,
                                             8000, 12000, 16000, 25000, 50000, 100000, UINT32_MAX};

uint32_t perf_bucket_edge_us(int i) { return (i >= 0 && i < PERF_BUCKETS) ? EDGE[i] : UINT32_MAX; }

void perf_reset(perf_hist_t* h) { memset(h, 0, sizeof(*h)); }

void perf_add(perf_hist_t* h, uint32_t us) {
  int i = 0;
  while (i < PERF_BUCKETS - 1 && us > EDGE[i]) i++;
  h->n[i]++;
  h->count++;
  h->total++;
  if (us > h->max_us) h->max_us = us;
  if (us > h->worst_us) {
    h->worst_us = us;
    if (us > PERF_BUDGET_US) LOG_W(TAG, "new worst frame: %u us (over the %u us budget)", (unsigned)us, PERF_BUDGET_US);
  }
  if (us > PERF_BUDGET_US) h->over_budget++;
}

static uint32_t pct(const perf_hist_t* h, uint32_t per_mille) {
  if (!h->count) return 0;
  uint32_t need = (uint32_t)(((uint64_t)h->count * per_mille + 999) / 1000), seen = 0;
  for (int i = 0; i < PERF_BUCKETS; i++) {
    seen += h->n[i];
    if (seen >= need) return i == PERF_BUCKETS - 1 ? h->max_us : EDGE[i];  // the open bucket: report the real max
  }
  return h->max_us;
}

void perf_window(perf_hist_t* h, perf_summary_t* out) {
  out->count = h->count;
  out->p50_us = pct(h, 500);
  out->p99_us = pct(h, 990);
  out->max_us = h->max_us;
  out->total = h->total;
  out->over_budget = h->over_budget;
  out->worst_us = h->worst_us;
  memset(h->n, 0, sizeof(h->n));
  h->count = h->max_us = 0;
}
