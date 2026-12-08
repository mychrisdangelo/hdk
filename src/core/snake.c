#include "core/snake.h"

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "core/ui/text.h"

static const char* TAG = "snake";
#define FIELD_Y 8  // px: playfield starts under the score bar

static uint32_t rnd(snake_t* g) {  // xorshift32: deterministic per seed (tests), no libc rand
  uint32_t x = g->rng ? g->rng : 0x9e3779b9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return g->rng = x;
}

static bool on_snake(const snake_t* g, int x, int y) {
  for (int i = 0; i < g->len; i++) {
    int k = (g->head - i + SNAKE_CELLS) % SNAKE_CELLS;
    if (g->x[k] == x && g->y[k] == y) return true;
  }
  return false;
}

static void place_food(snake_t* g) {
  if (g->len >= SNAKE_CELLS) return;
  for (int tries = 0; tries < 2000; tries++) {
    int x = (int)(rnd(g) % SNAKE_W), y = (int)(rnd(g) % SNAKE_H);
    if (!on_snake(g, x, y)) {
      g->fx = (uint8_t)x;
      g->fy = (uint8_t)y;
      return;
    }
  }
}

void snake_reset(snake_t* g, uint32_t seed) {
  int best = g->best;
  memset(g, 0, sizeof(*g));
  g->best = best;
  g->rng = seed | 1;
  g->len = 3;
  for (int i = 0; i < 3; i++) {  // horizontal, heading right, head at index 2
    g->x[i] = (uint8_t)(6 + i);
    g->y[i] = SNAKE_H / 2;
  }
  g->head = 2;
  g->dx = g->ndx = 1;
  place_food(g);
  g->state = SNAKE_READY;
  LOG_I(TAG, "new game (best %d)", g->best);
}

static uint32_t step_ms(const snake_t* g) {
  int ms = 170 - g->score * 5;
  return (uint32_t)(ms < 70 ? 70 : ms);
}

bool snake_press(snake_t* g, button_t b, uint32_t now) {
  int8_t dx = 0, dy = 0;
  if (b == BTN_UP) dy = -1;
  else if (b == BTN_DOWN) dy = 1;
  else if (b == BTN_LEFT) dx = -1;
  else if (b == BTN_RIGHT) dx = 1;
  if (dx || dy) {
    if (g->state == SNAKE_DEAD || g->state == SNAKE_PAUSED) return false;
    if (dx == -g->dx && dy == -g->dy) return false;  // can't reverse into yourself
    g->ndx = dx;
    g->ndy = dy;
    if (g->state == SNAKE_READY) {
      g->state = SNAKE_PLAYING;
      g->next_step = now;
      LOG_I(TAG, "go");
    }
    return true;
  }
  if (b == BTN_OPTIONS) {  // OPTIONS / START (+ on a Switch pad) = pause / resume, like any console game
    if (g->state == SNAKE_PLAYING) {
      g->state = SNAKE_PAUSED;
      LOG_I(TAG, "paused by OPTIONS (score %d)", g->score);
    } else if (g->state == SNAKE_PAUSED) {
      g->state = SNAKE_PLAYING;
      g->next_step = now;
      LOG_I(TAG, "resumed by OPTIONS");
    }
    return true;
  }
  if (b == BTN_CROSS) {
    if (g->state == SNAKE_DEAD) {
      if ((int32_t)(now - g->died_at) < 600) return true;  // don't restart from a panicked mash
      snake_reset(g, g->rng ^ now);
    } else if (g->state == SNAKE_PLAYING) {
      g->state = SNAKE_PAUSED;
      LOG_I(TAG, "paused (score %d)", g->score);
    } else if (g->state == SNAKE_PAUSED) {
      g->state = SNAKE_PLAYING;
      g->next_step = now;
      LOG_I(TAG, "playing");
    }
    return true;
  }
  return false;
}

int snake_tick(snake_t* g, uint32_t now) {
  if (g->state != SNAKE_PLAYING || (int32_t)(now - g->next_step) < 0) return 0;
  g->next_step = now + step_ms(g);
  g->dx = g->ndx;
  g->dy = g->ndy;
  int hx = g->x[g->head] + g->dx, hy = g->y[g->head] + g->dy;
  // walls wrap: the field is tiny, edges would end games too fast
  hx = (hx + SNAKE_W) % SNAKE_W;
  hy = (hy + SNAKE_H) % SNAKE_H;
  bool eat = hx == g->fx && hy == g->fy;
  if (eat) g->grow += 2;
  // moving into the current tail cell is fine unless we're growing (the tail moves away)
  int saved_len = g->len;
  if (!g->grow) g->len--;
  bool hit = on_snake(g, hx, hy);
  g->len = saved_len;
  if (hit) {
    g->state = SNAKE_DEAD;
    g->died_at = now;
    if (g->score > g->best) g->best = g->score;
    LOG_I(TAG, "crashed: score %d, best %d", g->score, g->best);
    return -1;
  }
  g->head = (g->head + 1) % SNAKE_CELLS;
  g->x[g->head] = (uint8_t)hx;
  g->y[g->head] = (uint8_t)hy;
  if (g->grow) {
    g->grow--;
    if (g->len < SNAKE_CELLS) g->len++;
  }
  if (eat) {
    g->score++;
    place_food(g);
    LOG_D(TAG, "ate: score %d len %d", g->score, g->len);
    return 1;
  }
  return 0;
}

static void cell(fb_t* fb, int x, int y, rgb_t c) { fb_rect(fb, x * 2, FIELD_Y + y * 2, 2, 2, c); }

void snake_render(const snake_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, char confirm) {
  char line[32], again[12];
  fb_rect(fb, 0, 0, 64, 7, rgb(12, 40, 24));
  snprintf(line, sizeof(line), "SNAKE %d", g->score);
  text_draw(fb, 1, 1, line, rgb(120, 255, 140));
  snprintf(line, sizeof(line), "HI %d", g->best);
  text_draw(fb, 64 - text_width(line) - (prompt_waiting ? 6 : 1), 1, line, rgb(110, 120, 130));
  if (prompt_waiting && (now / 300) % 2) glyph_draw(fb, 59, 1, GLYPH_BANG, rgb(255, 60, 200));  // Claude needs you
  fb_rect(fb, 0, 7, 64, 1, rgb(30, 60, 40));
  // food: a pulsing orange spark
  rgb_t food = (now / 250) % 2 ? rgb(255, 140, 40) : rgb(200, 90, 20);
  cell(fb, g->fx, g->fy, food);
  for (int i = g->len - 1; i >= 0; i--) {  // tail first so the head draws on top
    int k = (g->head - i + SNAKE_CELLS) % SNAKE_CELLS;
    int shade = 255 - (i * 150) / (g->len > 1 ? g->len : 1);
    rgb_t c = i == 0 ? rgb(200, 255, 200) : rgb(40, (uint8_t)shade, 70);
    if (g->state == SNAKE_DEAD) c = (now / 200) % 2 ? rgb(255, 60, 60) : rgb(120, 20, 20);
    cell(fb, g->x[k], g->y[k], c);
  }
  const char* msg = g->state == SNAKE_READY ? "ARROWS TO GO" : g->state == SNAKE_PAUSED ? "PAUSED" : NULL;
  if (g->state == SNAKE_DEAD && (int32_t)(now - g->died_at) > 600) {
    snprintf(again, sizeof(again), "%c: AGAIN", confirm ? confirm : 'X');
    msg = again;
  }
  if (msg) {
    int w = text_width(msg);
    fb_rect(fb, (64 - w) / 2 - 2, 17, w + 4, 9, rgb(0, 0, 0));
    text_draw(fb, (64 - w) / 2, 19, msg, rgb(255, 255, 255));
  }
}
