// See said.h. Pure: no allocation, no platform calls.
#include "core/claude/said.h"

#include <string.h>

#include "core/log.h"
#include "core/util.h"

static const char* TAG = "said";

// Typographic characters Claude writes often → what the 3x5 font can draw. Anything else non-ASCII is dropped.
typedef struct {
  uint32_t cp;
  const char* ascii;
} cp_map_t;
static const cp_map_t MAP[] = {
    {0x2018, "'"},  {0x2019, "'"},   {0x201C, "\""}, {0x201D, "\""}, {0x2013, "-"},  {0x2014, " - "}, {0x2026, "..."},
    {0x2022, "-"},  {0x00B7, "-"},   {0x2192, "->"}, {0x2190, "<-"}, {0x21D2, "=>"}, {0x2265, ">="},  {0x2264, "<="},
    {0x00D7, "x"},  {0x2715, "X"},   {0x2716, "X"},  {0x25CB, "O"},  {0x25B3, "^"},  {0x25A1, "[]"},  {0x2713, "OK"},
    {0x2714, "OK"}, {0x00A0, " "},   {0x2009, " "},  {0x202F, " "},  {0x00E9, "E"},  {0x00E8, "E"},   {0x00E0, "A"},
    {0x00FC, "U"},  {0x00F6, "O"},   {0x00E4, "A"},  {0x00F1, "N"},  {0x00E7, "C"},  {0x00B0, " DEG"},
};

// Decode one UTF-8 character at *p; advances *p. Returns 0 for an invalid / truncated sequence (skipped).
static uint32_t utf8_next(const unsigned char** p) {
  const unsigned char* s = *p;
  uint32_t c = s[0];
  int n = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
  if (n < 0) {  // a stray continuation byte
    *p = s + 1;
    return 0;
  }
  if (n == 0) {
    *p = s + 1;
    return c;
  }
  c &= 0x3F >> n;
  for (int i = 1; i <= n; i++) {
    if ((s[i] & 0xC0) != 0x80) {  // truncated (e.g. cut by the hook command's byte limit): drop it
      *p = s + i;
      return 0;
    }
    c = (c << 6) | (s[i] & 0x3F);
  }
  *p = s + n + 1;
  return c;
}

size_t said_clean(char* out, size_t n, const char* in) {
  if (!n) return 0;
  size_t o = 0;
  bool space = true;  // collapse runs, no leading space
  const unsigned char* p = (const unsigned char*)(in ? in : "");
  while (*p && o + 1 < n) {
    uint32_t c = utf8_next(&p);
    const char* rep = NULL;
    char one[2] = {0, 0};
    if (c == '\n' || c == '\r' || c == '\t' || c == ' ') {
      rep = " ";
    } else if (c == '`' || c == 0) {
      continue;  // code marks; invalid bytes
    } else if (c == '*' && *p == '*') {  // **bold**
      p++;
      continue;
    } else if (c == '_' && *p == '_') {  // __bold__
      p++;
      continue;
    } else if (c == '#' && space) {  // "## Heading" at the start of a line / after a space run
      while (*p == '#') p++;
      continue;
    } else if (c >= 0x20 && c < 0x7F) {
      one[0] = (char)c;
      rep = one;
    } else if (c >= 0x80) {
      for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++)
        if (MAP[i].cp == c) rep = MAP[i].ascii;
      if (!rep) continue;  // emoji, ⏺, box drawing…: nothing the font can draw
    } else {
      continue;  // other control characters
    }
    for (const char* r = rep; *r && o + 1 < n; r++) {
      if (*r == ' ') {
        if (space) continue;
        space = true;
      } else {
        space = false;
      }
      out[o++] = *r;
    }
  }
  while (o && out[o - 1] == ' ') o--;
  out[o] = 0;
  return o;
}

uint32_t said_key(const char* clean) {
  uint32_t h = 2166136261u;
  for (int i = 0; clean && clean[i] && i < 96; i++) {
    unsigned char c = (unsigned char)clean[i];
    if (c == '"') c = '\'';
    if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 32);
    h = (h ^ c) * 16777619u;
  }
  return h;
}

static void set_said(session_t* s, const char* clean, said_by_t by, uint32_t now, const char* why) {
  char* dst = by == SAID_YOU ? s->you : s->said;
  uint32_t* ms = by == SAID_YOU ? &s->you_ms : &s->said_ms;
  if (!strcmp(dst, clean)) {
    LOG_D(TAG, "session %.8s: %s unchanged (%s)", s->id, by == SAID_YOU ? "prompt" : "Claude's words", why);
    return;
  }
  str_copy(dst, APP_SAID_MAX, clean);
  *ms = now;
  LOG_I(TAG, "session %.8s: %s (%s, %u chars): '%.48s'", s->id, by == SAID_YOU ? "you said" : "Claude said", why,
        (unsigned)strlen(clean), clean);
}

void said_on_hook(session_t* s, const hook_t* h, uint32_t now) {
  if (!h->say[0]) return;
  if (h->agent_id[0]) return;  // inside a subagent: its words aren't the session's
  CORE_PSRAM_BSS static char clean[APP_SAID_MAX];  // static: the core runs on a small task stack (one hook at a time)
  if (!said_clean(clean, sizeof(clean), h->say)) return;
  uint32_t key = said_key(clean);
  switch (h->kind) {
    case HOOK_USER_PROMPT_SUBMIT: set_said(s, clean, SAID_YOU, now, "prompt"); break;
    case HOOK_STOP:
      s->said_key = key;
      set_said(s, clean, SAID_CLAUDE, now, "final message");
      break;
    case HOOK_PRE_TOOL_USE:
      if (key == s->said_key) {
        LOG_D(TAG, "session %.8s: same text as before (an earlier message), kept", s->id);
        break;
      }
      s->said_key = key;
      set_said(s, clean, SAID_CLAUDE, now, "narration");
      break;
    default: break;
  }
}
