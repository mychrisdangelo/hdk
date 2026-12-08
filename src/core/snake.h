// Snake: a tiny game for the PS menu while Claude works. Pure C (sim + unit tests + device).
// 32x12 cells of 2x2 px under a 7px score bar. D-pad steers, ✕ or OPTIONS pause/resume, ✕ restart, ○ back (app.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"
#include "core/ui/fb.h"

#define SNAKE_W 32
#define SNAKE_H 12
#define SNAKE_CELLS (SNAKE_W * SNAKE_H)

typedef enum { SNAKE_READY, SNAKE_PLAYING, SNAKE_PAUSED, SNAKE_DEAD } snake_state_t;

typedef struct {
  uint8_t x[SNAKE_CELLS], y[SNAKE_CELLS];  // ring buffer, head at [head]
  int head, len, grow;
  int8_t dx, dy, ndx, ndy;                 // current / queued direction
  uint8_t fx, fy;                          // food
  snake_state_t state;
  int score, best;
  uint32_t next_step, rng, died_at;
} snake_t;

void snake_reset(snake_t* g, uint32_t seed);
bool snake_press(snake_t* g, button_t b, uint32_t now);  // true if the press was used
// Advances the game; returns +1 ate, -1 died, 0 otherwise (caller turns these into rumble).
int snake_tick(snake_t* g, uint32_t now);
// confirm = the letter of the confirm button on the connected controller ('X' for the cross, 'A' on a Switch pad).
void snake_render(const snake_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, char confirm);
