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
// Ticker timing. One pixel step every TICKER_STEP_MS (20 px/s), a whole number of frames (core/frame.h) so every
// step is shown for the same number of frames. Pauses TICKER_PAUSE_MS at the start of each lap.
#define TICKER_STEP_MS 50
#define TICKER_PAUSE_MS 1000
#define TICKER_GAP 12  // px between the end of the text and its next lap
// Scroll offset (px, >= 0) of a ticker whose text is text_w px wide, at time now_ms. Pure function of time:
// the same now_ms always gives the same offset, whatever the frame rate.
int text_ticker_offset(int text_w, uint32_t now_ms);
// Static if s fits in w pixels, otherwise scrolls left (see TICKER_*) within [x, x+w).
void text_ticker(fb_t* fb, int x, int y, int w, const char* s, rgb_t c, uint32_t now_ms);
// Big letters (ui/bigfont.c): a 5x7 proportional font (real M / W / N; I, 1, punctuation narrow), each pixel drawn
// sx wide and sy tall (crisp blocks). Height = TEXT_BIG_H * sy; 1 px (× sx) between glyphs. Only pixels with
// clip_x0 <= px < clip_x1 are drawn. Returns x after the last glyph (and its space).
#define TEXT_BIG_H 7
int text_width_big(const char* s, int sx);
int text_draw_big(fb_t* fb, int x, int y, const char* s, rgb_t c, int sx, int sy, int clip_x0, int clip_x1);
// 5x5 glyph sprites for controller buttons.
typedef enum { GLYPH_CROSS, GLYPH_CIRCLE, GLYPH_TRIANGLE, GLYPH_SQUARE, GLYPH_SPARK, GLYPH_CHECK, GLYPH_BANG,
              GLYPH_FF /* ⏵⏵ */, GLYPH_PAUSE /* ⏸ */,
              GLYPH_DOT /* ⏺ */, GLYPH_CHEVRON /* ❯ */, GLYPH_PAD } glyph_t;
void glyph_draw(fb_t* fb, int x, int y, glyph_t g, rgb_t c);
