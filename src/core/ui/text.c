#include "core/ui/text.h"

#include <string.h>

// rows: 3-bit masks, 4 = left column
typedef struct {
  char ch;
  uint8_t rows[5];
} glyph3x5_t;

static const glyph3x5_t FONT[] = {
    {'A', {2, 5, 7, 5, 5}}, {'B', {6, 5, 6, 5, 6}}, {'C', {3, 4, 4, 4, 3}}, {'D', {6, 5, 5, 5, 6}},
    {'E', {7, 4, 6, 4, 7}}, {'F', {7, 4, 6, 4, 4}}, {'G', {3, 4, 5, 5, 3}}, {'H', {5, 5, 7, 5, 5}},
    {'I', {7, 2, 2, 2, 7}}, {'J', {1, 1, 1, 5, 2}}, {'K', {5, 5, 6, 5, 5}}, {'L', {4, 4, 4, 4, 7}},
    {'M', {5, 7, 7, 5, 5}}, {'N', {5, 7, 7, 7, 5}}, {'O', {2, 5, 5, 5, 2}}, {'P', {6, 5, 6, 4, 4}},
    {'Q', {2, 5, 5, 7, 3}}, {'R', {6, 5, 6, 5, 5}}, {'S', {3, 4, 2, 1, 6}}, {'T', {7, 2, 2, 2, 2}},
    {'U', {5, 5, 5, 5, 7}}, {'V', {5, 5, 5, 5, 2}}, {'W', {5, 5, 7, 7, 5}}, {'X', {5, 5, 2, 5, 5}},
    {'Y', {5, 5, 2, 2, 2}}, {'Z', {7, 1, 2, 4, 7}}, {'0', {7, 5, 5, 5, 7}}, {'1', {2, 6, 2, 2, 7}},
    {'2', {6, 1, 2, 4, 7}}, {'3', {6, 1, 2, 1, 6}}, {'4', {5, 5, 7, 1, 1}}, {'5', {7, 4, 6, 1, 6}},
    {'6', {3, 4, 7, 5, 7}}, {'7', {7, 1, 2, 2, 2}}, {'8', {7, 5, 7, 5, 7}}, {'9', {7, 5, 7, 1, 6}},
    {' ', {0, 0, 0, 0, 0}}, {'.', {0, 0, 0, 0, 2}}, {':', {0, 2, 0, 2, 0}}, {'-', {0, 0, 7, 0, 0}},
    {'?', {6, 1, 2, 0, 2}}, {'!', {2, 2, 2, 0, 2}}, {'/', {1, 1, 2, 4, 4}}, {'>', {4, 2, 1, 2, 4}},
    {'<', {1, 2, 4, 2, 1}}, {'\'', {2, 2, 0, 0, 0}}, {'_', {0, 0, 0, 0, 7}}, {'(', {1, 2, 2, 2, 1}},
    {')', {4, 2, 2, 2, 4}}, {'=', {0, 7, 0, 7, 0}}, {'+', {0, 2, 7, 2, 0}}, {'*', {0, 5, 2, 5, 0}},
    {'#', {5, 7, 5, 7, 5}}, {',', {0, 0, 0, 2, 4}}, {'&', {2, 5, 2, 5, 3}}, {'[', {6, 4, 4, 4, 6}},
    {']', {3, 1, 1, 1, 3}}, {'|', {2, 2, 2, 2, 2}}, {'"', {5, 5, 0, 0, 0}}, {'$', {3, 6, 7, 3, 6}},
    {'%', {5, 1, 2, 4, 5}}, {'@', {7, 5, 7, 4, 7}}, {'~', {0, 3, 6, 0, 0}}, {'{', {3, 2, 6, 2, 3}},
    {'}', {6, 2, 3, 2, 6}}, {';', {0, 2, 0, 2, 4}}, {'\\', {4, 4, 2, 1, 1}}, {'^', {2, 5, 0, 0, 0}},
    {'`', {4, 2, 0, 0, 0}},
};

static const uint8_t* glyph_rows(char ch) {
  if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
  for (size_t i = 0; i < sizeof(FONT) / sizeof(FONT[0]); i++)
    if (FONT[i].ch == ch) return FONT[i].rows;
  return glyph_rows('?');
}

// Dots in a run sit 2 px apart ("..." reads as one ellipsis, like the terminal's "…"); everything else is 4 px.
static int adv(const char* s) { return s[0] == '.' && s[1] == '.' ? 2 : TEXT_ADV; }

int text_width(const char* s) {
  int w = 0;
  if (s)
    for (; *s; s++) w += adv(s);
  return w ? w - 1 : 0;
}

int text_draw_clip(fb_t* fb, int x, int y, const char* s, rgb_t c, int clip_x0, int clip_x1) {
  if (!s) return x;
  for (; *s; x += adv(s), s++) {
    if (x >= clip_x1) break;
    if (x + 3 <= clip_x0) continue;
    const uint8_t* rows = glyph_rows(*s);
    for (int j = 0; j < TEXT_H; j++)
      for (int i = 0; i < 3; i++)
        if ((rows[j] & (4 >> i)) && x + i >= clip_x0 && x + i < clip_x1) fb_px(fb, x + i, y + j, c);
  }
  return x;
}

int text_ticker_offset(int text_w, uint32_t now_ms) {
  uint32_t period = (uint32_t)(text_w + TICKER_GAP);  // px per lap
  uint32_t cycle = TICKER_PAUSE_MS + period * TICKER_STEP_MS;
  uint32_t t = now_ms % cycle;
  return t < TICKER_PAUSE_MS ? 0 : (int)((t - TICKER_PAUSE_MS) / TICKER_STEP_MS);
}

void text_ticker(fb_t* fb, int x, int y, int w, const char* s, rgb_t c, uint32_t now_ms) {
  int tw = text_width(s);
  if (tw <= w) {
    text_draw_clip(fb, x, y, s, c, x, x + w);
    return;
  }
  int off = text_ticker_offset(tw, now_ms);
  text_draw_clip(fb, x - off, y, s, c, x, x + w);
  text_draw_clip(fb, x - off + tw + TICKER_GAP, y, s, c, x, x + w);
}

static const char* GLYPHS[][5] = {
    [GLYPH_CROSS] = {"#...#", ".#.#.", "..#..", ".#.#.", "#...#"},
    [GLYPH_CIRCLE] = {".###.", "#...#", "#...#", "#...#", ".###."},
    [GLYPH_TRIANGLE] = {"..#..", ".#.#.", ".#.#.", "#...#", "#####"},
    [GLYPH_SQUARE] = {"#####", "#...#", "#...#", "#...#", "#####"},
    [GLYPH_SPARK] = {"#.#.#", ".###.", "#####", ".###.", "#.#.#"},
    [GLYPH_CHECK] = {"....#", "...##", "#.##.", "###..", ".#..."},
    [GLYPH_BANG] = {"..#..", "..#..", "..#..", ".....", "..#.."},
    [GLYPH_FF] = {".....", "#..#.", "##.##", "#..#.", "....."},
    [GLYPH_PAUSE] = {".....", "#.#..", "#.#..", "#.#..", "....."},
    [GLYPH_DOT] = {".....", ".##..", "####.", "####.", ".##.."},
    [GLYPH_CHEVRON] = {"#....", ".#...", "..#..", ".#...", "#...."},
    [GLYPH_PAD] = {".....", "#####", "#.#.#", "#####", "#...#"},
};

void glyph_draw(fb_t* fb, int x, int y, glyph_t g, rgb_t c) {
  for (int j = 0; j < 5; j++)
    for (int i = 0; i < 5; i++)
      if (GLYPHS[g][j][i] == '#') fb_px(fb, x + i, y + j, c);
}
