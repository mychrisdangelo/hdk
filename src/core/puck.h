#pragma once
// HOCKEY: two-player air hockey on the 64x32 panel (an original take on the table game). Player 1 (red) defends
// the left goal, player 2 (blue) the right one; each moves a paddle anywhere in their own half with the left stick
// or the d-pad. Hit the puck off the boards into the other goal; first to PUCK_WIN wins. With no second controller,
// player 2 is the computer (puck_set_cpu). Fixed 25 ms steps, Q8 fixed point, deterministic (unit tests + goldens).
#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"
#include "core/ui/fb.h"

#define PUCK_TICK_MS 25
#define PUCK_WIN 7
#define PUCK_Q 256
#define PUCK_PADDLE_R 3        // paddle radius, px (drawn 5x5 + the rim)
#define PUCK_R 1               // puck radius, px (drawn 2x2)
#define PUCK_GOAL_Y0 10        // goal mouths: rows 10..21 at both ends
#define PUCK_GOAL_Y1 21
#define PUCK_PADDLE_V 400      // Q8 px per step at full stick (1.56 px)
#define PUCK_CPU_V 230         // the computer is slower than a person at full stick
#define PUCK_MAX_V 900         // puck speed cap, Q8 px per step (3.5 px)
#define PUCK_SERVE_MS 1000     // after a goal the puck sits still (blinking) this long
#define PUCK_GUARD_MS 1200     // game over: ✕ restarts only after this (no accidental restart)

typedef enum { PUCK_TITLE, PUCK_PLAYING, PUCK_PAUSED, PUCK_OVER } puck_state_t;

enum {  // events from puck_tick (bit mask)
  PUCK_EV_START = 1,
  PUCK_EV_HIT1 = 2,  // player 1 hit the puck
  PUCK_EV_HIT2 = 4,
  PUCK_EV_WALL = 8,
  PUCK_EV_GOAL1 = 16,  // player 1 scored
  PUCK_EV_GOAL2 = 32,
  PUCK_EV_OVER = 64,
};

typedef struct {
  int32_t x, y;    // centre, Q8 px
  int32_t vx, vy;  // this step's actual movement (Q8): what a hit passes on to the puck
} puck_body_t;

typedef struct {
  puck_state_t state;
  uint32_t sim_t, steps;
  uint32_t rng;
  puck_body_t pad[2];  // [0] player 1 (left, red), [1] player 2 (right, blue)
  puck_body_t puck;
  int score[2];
  int winner;          // 0 / 1 once over
  bool cpu;            // player 2 is the computer (no second controller)
  uint32_t serve_until;  // puck frozen until then (sim time)
  uint32_t ended_at;
  uint32_t hits, rally, best_rally;  // rally: hits since the last goal
  // input, set every tick by the app: held roles (d-pad) + stick per player
  uint32_t held[2];
  int16_t lx[2], ly[2];
  int16_t trail_x, trail_y;  // last drawn puck pixel (a faint trail)
} puck_t;

void puck_reset(puck_t* g, uint32_t seed);          // title screen, scores 0
bool puck_press(puck_t* g, int player, button_t b, uint32_t now);  // ✕ starts / restarts, OPTIONS pauses (either player)
void puck_set_input(puck_t* g, int player, uint32_t held_roles, int lx, int ly);
void puck_set_cpu(puck_t* g, bool cpu);
int puck_tick(puck_t* g, uint32_t now);  // runs the fixed steps due; returns PUCK_EV_* bits
void puck_pause(puck_t* g);
bool puck_running(const puck_t* g);
// p2_name: what to show for player 2 on the title ("CPU" or the controller); kind/layout: button glyphs.
void puck_render(const puck_t* g, fb_t* fb, uint32_t now, pad_kind_t kind, int layout);

// test hooks
void puck_place(puck_t* g, int x, int y, int vx_q8, int vy_q8);  // the puck, px; velocity Q8/step; unfreezes it
void puck_place_paddle(puck_t* g, int player, int x, int y);
