// Golden-frame helper for native tests. UPDATE_GOLDEN=1 rewrites goldens; otherwise compares.
// Goldens live in test/golden/*.ppm (64x32 P6). On mismatch the actual frame is written to
// logs/golden-actual-<name>.ppm for inspection.
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "core/ui/fb.h"

static inline void golden_check(const fb_t* fb, const char* name) {
  uint8_t ppm[FB_BYTES + 32];
  size_t n = fb_to_ppm(fb, ppm, sizeof(ppm));
  char path[256], actual[256];
  snprintf(path, sizeof(path), "test/golden/%s.ppm", name);
  snprintf(actual, sizeof(actual), "logs/golden-actual-%s.ppm", name);
  const char* upd = getenv("UPDATE_GOLDEN");
  if (upd && upd[0] == '1') {
    FILE* f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL_MESSAGE(f, path);
    fwrite(ppm, 1, n, f);
    fclose(f);
    fprintf(stderr, "I golden: UPDATED %s\n", path);
    return;
  }
  FILE* f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "E golden: missing %s (run with UPDATE_GOLDEN=1)\n", path);
    TEST_FAIL_MESSAGE("golden missing");
  }
  uint8_t want[FB_BYTES + 32];
  size_t m = fread(want, 1, sizeof(want), f);
  fclose(f);
  if (m != n || memcmp(want, ppm, n) != 0) {
    FILE* a = fopen(actual, "wb");
    if (a) { fwrite(ppm, 1, n, a); fclose(a); }
    int diff = 0;
    for (size_t i = 0; i < n && i < m; i++) diff += want[i] != ppm[i];
    fprintf(stderr, "E golden: %s differs (%d bytes); actual -> %s\n", name, diff, actual);
    TEST_FAIL_MESSAGE("golden mismatch");
  }
  fprintf(stderr, "I golden: %s OK\n", name);
}
