// 3x5 pixel font (same glyphs as docs/assets/pixel.js) + text drawing with clipping and tickers.
// Text is drawn upper-case; unknown characters render as '?'. Advance = 4px, line height = 6px.
#pragma once
#include <stdint.h>

#include "core/ui/fb.h"

#define TEXT_ADV 4
#define TEXT_H 5
#define TEXT_LINE 6

int text_width(const char* s);  // pixels (0 for empty)
// Draw s at (x,y), only pixels with clip_x0 <= px < clip_x1. Returns x after the last glyph.
int text_draw_clip(fb_t* fb, int x, int y, const char* s, rgb_t c, int clip_x0, int clip_x1);
static inline int text_draw(fb_t* fb, int x, int y, const char* s, rgb_t c) {
  return text_draw_clip(fb, x, y, s, c, 0, FB_W);
}
// Static if s fits in w pixels, otherwise scrolls left at ~20px/s (pauses 1s at the start) within [x, x+w).
void text_ticker(fb_t* fb, int x, int y, int w, const char* s, rgb_t c, uint32_t now_ms);
// 5x5 glyph sprites for controller buttons.
typedef enum { GLYPH_CROSS, GLYPH_CIRCLE, GLYPH_TRIANGLE, GLYPH_SQUARE, GLYPH_SPARK, GLYPH_CHECK, GLYPH_BANG,
              GLYPH_FF /* ⏵⏵ */, GLYPH_PAUSE /* ⏸ */,
              GLYPH_DOT /* ⏺ */, GLYPH_CHEVRON /* ❯ */, GLYPH_PAD } glyph_t;
void glyph_draw(fb_t* fb, int x, int y, glyph_t g, rgb_t c);
