// PRISM: a horizontal-scrolling shooter. Pure C (sim + unit tests + device). Design notes at the top of
// core/prism.c.
//
// App-registry-shaped interface (like LANDER / DUSTRUN): reset(seed) / press(button, now) /
// set_held(roles, lx, ly, now) + tick(now) → events / render(fb, now, prompt_waiting, labels). One static struct,
// fixed pools, nothing allocated.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"
#include "core/padmap.h"
#include "core/ui/fb.h"

#define PRISM_TICK_MS 25
#define PRISM_FIELD_Y 7  // first row of the play field (rows 0..5 = the bar, row 6 = its rule)
#define PRISM_FIELD_H (32 - PRISM_FIELD_Y)
#define PRISM_RING 128   // terrain columns kept (a power of two ≥ the screen + look-ahead)

#define PRISM_SHOTS 16   // your bullets on screen at once (more are simply not fired)
#define PRISM_FOES 10    // enemies at once
#define PRISM_HOT 14     // enemy bullets at once
#define PRISM_SHARDS 3   // shards floating at once
#define PRISM_BOOMS 8    // explosions at once
#define PRISM_SLOTS 3    // the prism holds this many shards

// Tuning (per 25 ms tick, Q8 px: 256 = 1 px).
#define PRISM_SCROLL 128          // 0.5 px/tick = 20 px/s
#define PRISM_SHIP_SPEED 200      // ≈ 31 px/s at full deflection
#define PRISM_STAGE_LEN 1100      // columns of waves before the guardian (≈ 55 s)
#define PRISM_LIVES 3
#define PRISM_SHARD_CYCLE_MS 700  // a floating shard shows each colour this long: catch the one you want
#define PRISM_INVULN_MS 2000      // after losing a life
#define PRISM_PULSE_MS 160        // a d-pad press with no release info (keyboard / API) moves this long
#define PRISM_FIRE_PULSE_MS 600   // a ✕ press with no release info fires this long
#define PRISM_GUARD_MS 900        // after game over, ✕ is ignored this long (panicked mashing)

typedef enum { PRISM_TITLE, PRISM_PLAYING, PRISM_PAUSED, PRISM_OVER } prism_state_t;
typedef enum { SHARD_NONE, SHARD_RED, SHARD_GREEN, SHARD_BLUE } prism_colour_t;
typedef enum { FOE_NONE, FOE_DART, FOE_HOOK, FOE_TURRET, FOE_CARRIER, FOE_GUARDIAN } prism_foe_kind_t;

// prism_tick events (bits), turned into rumble by the app.
enum {
  PRISM_EV_START = 1,
  PRISM_EV_KILL = 2,
  PRISM_EV_HURT = 4,    // you lost a life
  PRISM_EV_SHARD = 8,   // you caught a shard
  PRISM_EV_FLARE = 16,
  PRISM_EV_GUARDIAN = 32,  // the stage's guardian arrived
  PRISM_EV_CLEAR = 64,     // guardian down: next stage
  PRISM_EV_OVER = 128,
};

typedef struct {
  pad_kind_t kind;
  face_layout_t layout;
} prism_labels_t;

typedef struct {
  int32_t x, y, vx, vy;  // Q8 px (screen x, screen y)
  uint8_t power;         // damage (your shots)
  bool used;
} prism_bullet_t;

typedef struct {
  uint8_t kind;       // prism_foe_kind_t; FOE_NONE = free slot
  int8_t hp;
  uint8_t flash;      // ticks to draw white (hit)
  bool ceiling;       // turret: hangs from the roof
  int32_t x, y;       // Q8 px, top-left (screen)
  int32_t vx, vy;
  uint32_t age;       // ticks alive
  uint16_t phase;     // movement phase / fire timer
  bool carries;       // drops a shard when destroyed
} prism_foe_t;

typedef struct {
  int32_t x, y;  // Q8 px, centre
  uint32_t born;  // tick (steps) it appeared: its colour cycles from then
  bool used;
} prism_shard_t;

typedef struct {
  int16_t x, y;
  uint8_t age, size;  // ticks; 0 = free
  rgb_t c;
} prism_boom_t;

typedef struct {
  prism_state_t state;
  uint32_t rng, seed;
  uint32_t sim_t;   // time of the next physics step
  uint32_t steps;   // ticks played this run
  uint32_t scroll_q;  // Q8 columns scrolled
  // terrain: rows of rock from the roof / from the floor per world column, in a ring
  uint8_t roof[PRISM_RING], floor_[PRISM_RING];
  uint32_t gen_col;
  int8_t roof_h, floor_h, roof_d, floor_d;  // generator walk
  uint32_t next_wave;    // world column of the next wave
  uint8_t wave_left, wave_kind;  // the wave being spawned: how many more, which kind…
  uint16_t wave_gap;     // …ticks between them…
  uint16_t wave_timer;
  int16_t wave_row;      // …entry row (Q0, screen)
  uint8_t wave_carrier;  // index of the member that carries a shard (0xff none)
  // you
  int32_t x, y;  // Q8 px, ship top-left (5x3)
  int lives;
  uint8_t slots[PRISM_SLOTS];  // prism_colour_t, oldest first
  uint16_t cooldown;
  uint32_t invuln_until;
  // the guardian
  bool guardian_due, guardian_on;
  uint8_t stage;          // 1, 2, …
  uint32_t stage_from;     // world column the stage started at
  uint32_t stage_at;       // tick the stage started (its banner)
  int guardian_slot;       // foes[] index of the guardian (-1 none)
  int guardian_hp_max;
  uint8_t waves;           // waves spawned this stage
  // pools
  prism_bullet_t shots[PRISM_SHOTS], hot[PRISM_HOT];
  prism_foe_t foes[PRISM_FOES];
  prism_shard_t shards[PRISM_SHARDS];
  prism_boom_t booms[PRISM_BOOMS];
  // score
  int score, best;
  bool new_best;
  uint32_t ended_at, flare_at, clear_at;
  rgb_t flare_c;  // the prism's colour when it broke (the flare washes the field in it)
  // inputs
  uint32_t held;  // roles held (real controller)
  int16_t lx, ly;
  uint32_t pulse_until[4];  // up, down, left, right pulses from presses
  uint8_t pulse_dir;        // which of them
  uint32_t fire_until;
} prism_t;

// New run on the title screen (best kept).
void prism_reset(prism_t* g, uint32_t seed);
// A button went down (a role). Returns true if the game used it. ✕ fires (and starts / restarts), □ flare,
// OPTIONS pauses, d-pad moves.
bool prism_press(prism_t* g, button_t b, uint32_t now);
// What the real controller holds (roles) + the left stick (-512..511). Keyboard / API: 0, 0, 0.
void prism_set_held(prism_t* g, uint32_t held_roles, int lx, int ly, uint32_t now);
// Runs the game up to `now`; returns PRISM_EV_* bits.
int prism_tick(prism_t* g, uint32_t now);
void prism_pause(prism_t* g);  // PLAYING → PAUSED (no-op otherwise)
bool prism_running(const prism_t* g);
void prism_render(const prism_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, prism_labels_t labels);

// Helpers (tests).
uint32_t prism_col(const prism_t* g);                       // world column under the screen's left edge
bool prism_rock(const prism_t* g, uint32_t col, int row);   // is this cell rock? (screen row)
int prism_damage(const prism_t* g);                         // shot damage from the red shards
int prism_ways(const prism_t* g);                           // shots per volley from the green shards
int prism_cooldown_ticks(const prism_t* g);                 // ticks between volleys from the blue shards
rgb_t prism_colour(const prism_t* g);                       // the prism's mixed colour
prism_colour_t prism_shard_colour(const prism_shard_t* s, uint32_t steps);  // the colour it shows at this tick
int prism_add_shard(prism_t* g, prism_colour_t c);          // push a shard (oldest falls out); returns the dropped one
int prism_spawn(prism_t* g, prism_foe_kind_t kind, int x, int y);  // test hook: a foe at screen px; slot or -1
int prism_foes_alive(const prism_t* g);
const char* prism_foe_name(int kind);
