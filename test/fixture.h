// Loads test/fixtures/<name>.json (shared with the pytest integration suite).
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <unity.h>

static inline char* fixture(const char* name, size_t* len) {
  char path[256];
  snprintf(path, sizeof(path), "test/fixtures/%s.json", name);
  FILE* f = fopen(path, "rb");
  TEST_ASSERT_NOT_NULL_MESSAGE(f, path);
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  char* buf = malloc((size_t)n + 1);
  size_t got = fread(buf, 1, (size_t)n, f);
  fclose(f);
  buf[got] = 0;
  if (len) *len = got;
  return buf;
}
