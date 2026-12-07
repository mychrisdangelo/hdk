#include "core/jsontrim.h"

#include <cJSON.h>
#include <stdio.h>
#include <string.h>

#include "core/log.h"

static const char* TAG = "jsontrim";

// Room the marker needs: "…" (3 bytes) + "[+" + up to 10 digits + "]".
#define MARKER_MAX 16

static const char* find(const char* hay, size_t n, const char* needle) {
  size_t m = strlen(needle);
  if (m == 0 || n < m) return NULL;
  for (size_t i = 0; i + m <= n; i++)
    if (hay[i] == needle[0] && !memcmp(hay + i, needle, m)) return hay + i;
  return NULL;
}

bool hook_body_is_verbatim(const char* buf, size_t len) {
  if (!buf) return false;
  if (find(buf, len, "\"AskUserQuestion\"")) return true;
  return len <= JSONTRIM_VERBATIM_MAX && find(buf, len, "\"ExitPlanMode\"") != NULL;
}

// Longest prefix of the string content s[0..n) that is <= want bytes, ends on an escape boundary and
// doesn't split a UTF-8 sequence.
static size_t safe_cut(const char* s, size_t n, size_t want) {
  size_t cut = want < n ? want : n;
  for (size_t i = 0; i < cut;) {
    if (s[i] == '\\') {
      size_t esc = (i + 1 < n && s[i + 1] == 'u') ? 6 : 2;
      if (i + esc > cut) {
        cut = i;
        break;
      }
      i += esc;
    } else {
      i++;
    }
  }
  while (cut > 0 && cut < n && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--;  // s[cut] continues a character
  return cut;
}

size_t json_trim_long_strings(char* buf, size_t len, size_t max_field, jsontrim_stats_t* stats) {
  jsontrim_stats_t st = {0, 0};
  if (!buf || !len) {
    if (stats) *stats = st;
    return len;
  }
  size_t r = 0, w = 0;
  while (r < len) {
    if (buf[r] != '"') {
      buf[w++] = buf[r++];
      continue;
    }
    // string literal: find its closing quote
    size_t start = r + 1, e = start;
    while (e < len && buf[e] != '"') e += buf[e] == '\\' ? 2 : 1;
    if (e >= len) {  // unterminated: copy the rest unchanged
      memmove(buf + w, buf + r, len - r);
      w += len - r;
      r = len;
      break;
    }
    size_t raw = e - start;
    if (raw > max_field + MARKER_MAX) {
      size_t cut = safe_cut(buf + start, raw, max_field);
      char marker[MARKER_MAX + 1];
      int mn = snprintf(marker, sizeof(marker), "\xe2\x80\xa6[+%zu]", raw - cut);
      buf[w++] = '"';
      memmove(buf + w, buf + start, cut);
      w += cut;
      memcpy(buf + w, marker, (size_t)mn);
      w += (size_t)mn;
      buf[w++] = '"';
      st.strings_trimmed++;
    } else {
      memmove(buf + w, buf + r, raw + 2);
      w += raw + 2;
    }
    r = e + 1;
  }
  if (w < len) buf[w] = 0;
  st.bytes_saved = len - w;
  if (stats) *stats = st;
  return w;
}

size_t hook_body_compact(char* buf, size_t len, size_t max_field, jsontrim_stats_t* stats) {
  if (stats) memset(stats, 0, sizeof(*stats));
  if (!buf || len <= max_field) return len;
  if (hook_body_is_verbatim(buf, len)) {
    LOG_I(TAG, "AskUserQuestion / ExitPlanMode body (%u bytes) kept verbatim (echoed back in the answer)", (unsigned)len);
    return len;
  }
  if (find(buf, len, "\"ExitPlanMode\""))
    LOG_W(TAG, "ExitPlanMode body %u bytes > %u: trimmed, so the plan is answered in the terminal", (unsigned)len,
          (unsigned)JSONTRIM_VERBATIM_MAX);
  jsontrim_stats_t st;
  size_t n = json_trim_long_strings(buf, len, max_field, &st);
  if (st.strings_trimmed) LOG_I(TAG, "trimmed %u string(s): %u -> %u bytes", (unsigned)st.strings_trimmed, (unsigned)len, (unsigned)n);
  if (stats) *stats = st;
  return n;
}

int json_max_depth(const char* buf, size_t len) {
  int d = 0, max = 0;
  bool in_str = false;
  for (size_t i = 0; buf && i < len; i++) {
    char c = buf[i];
    if (in_str) {
      if (c == '\\') i++;  // skip the escaped character (\" doesn't end the string)
      else if (c == '"') in_str = false;
    } else if (c == '"') {
      in_str = true;
    } else if (c == '[' || c == '{') {
      if (++d > max) max = d;
    } else if ((c == ']' || c == '}') && d > 0) {
      d--;
    }
  }
  return max;
}

cJSON* json_parse_bounded(const char* buf, size_t len) {
  if (!buf) {
    buf = "";
    len = 0;
  }
  int d = json_max_depth(buf, len);
  if (d > JSON_MAX_DEPTH) {
    LOG_W(TAG, "JSON nested %d deep (> %d): refused before parsing (cJSON recursion would overflow the stack)", d,
          JSON_MAX_DEPTH);
    return NULL;
  }
  return cJSON_ParseWithLength(buf, len);
}
