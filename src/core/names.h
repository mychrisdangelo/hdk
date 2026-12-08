// Suggested session NAMES (PS → session → NAME → PICK A NAME, and the web page's "Suggest" list via
// GET /api/v1/names). One source: web/names.txt → src/core/names.c (tools/gen_web.py). A-Z, ≤ 8 letters, sorted.
#pragma once

#define NAME_SUGGESTION_MAX_LEN 8
extern const char* const NAME_SUGGESTIONS[];
extern const int NAME_SUGGESTION_COUNT;
