#pragma once
#include <stddef.h>
#include <string.h>

// Bounded copy that always NUL-terminates; replaces newlines/tabs with spaces (display-safe).
static inline void str_copy(char* dst, size_t n, const char* src) {
  if (!n) return;
  size_t i = 0;
  for (; src && src[i] && i + 1 < n; i++) dst[i] = (src[i] == '\n' || src[i] == '\r' || src[i] == '\t') ? ' ' : src[i];
  dst[i] = 0;
}
static inline const char* path_basename(const char* p) {
  if (!p) return "";
  const char* end = p + strlen(p);
  while (end > p && end[-1] == '/') end--;
  const char* b = end;
  while (b > p && b[-1] != '/') b--;
  return b;
}
