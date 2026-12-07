#pragma once
#include <stddef.h>
#include <string.h>

// Big static buffers of the core (the core runs on one task, so statics instead of stack): on the device they go
// to PSRAM (internal RAM is the scarce one: WiFi + BT + DMA). Same section as ESP-IDF's EXT_RAM_BSS_ATTR (needs
// CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY, on in sdkconfig.defaults); no ESP-IDF include, nothing on the host.
#ifdef ESP_PLATFORM
#define CORE_PSRAM_BSS_(n) __attribute__((section(".ext_ram.bss.core" #n)))
#define CORE_PSRAM_BSS_X(n) CORE_PSRAM_BSS_(n)
#define CORE_PSRAM_BSS CORE_PSRAM_BSS_X(__COUNTER__)
#else
#define CORE_PSRAM_BSS
#endif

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
