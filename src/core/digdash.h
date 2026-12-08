// DIGDASH: an endless side-scrolling pogo platformer. Pure C (sim + unit tests + device). Design notes at the
// top of core/digdash.c.
//
// App-registry-shaped interface (like PRISM / LANDER): reset(seed) / press(button, now) /
// set_held(roles, lx, now) + tick(now) → events / render(fb, now, prompt_waiting, labels). One static struct, fixed
// pools, nothing allocated.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"
#include "core/padmap.h"
#include "core/ui/fb.h"

#define DIGDASH_TICK_MS 25
#define DIGDASH_FIELD_Y 0   // the whole screen is play field (score + hearts are drawn over it)
#define DIGDASH_RING 128    // ground columns kept (≥ screen + look-ahead + the longest chunk)
#define DIGDASH_THINGS 12   // enemies / mounds / crates at once
#define DIGDASH_COINS 20
#define DIGDASH_SEEDS 6
#define DIGDASH_PUFFS 8
#define DIGDASH_LIVES 3

// Hero: x, y = the top-left of the body (5 wide, 9 tall; 12 tall with the shovel pointed down). The sprite is 8 wide
// (the shovel / the pack on your back stick out).
#define DIGDASH_HERO_W 5
#define DIGDASH_HERO_H 9
#define DIGDASH_POGO_H 13
#define DIGDASH_CAM_X 24     // the camera follows you forward once you pass this screen column (never back)

// Tuning (per 25 ms tick, Q8 px: 256 = 1 px). Snappy, not floaty: a full jump is ~0.5 s.
#define DIGDASH_GRAVITY 60        // ≈ 375 px/s²
#define DIGDASH_VY_MAX 1024       // terminal fall speed (4 px/tick)
#define DIGDASH_JUMP 600          // ✕ on the ground: ≈ 12 px, held; let go early and…
#define DIGDASH_JUMP_CUT 220      // …the rise is cut to this (a short hop)
#define DIGDASH_BOUNCE 560        // a pogo bounce (≈ 10 px), quick
#define DIGDASH_BOUNCE_HIGH 680   // …with ✕ held (or pressed just before): ≈ 15 px
#define DIGDASH_WALK 168          // ←/→: 0.66 px/tick ≈ 26 px/s
#define DIGDASH_COYOTE_TICKS 3    // run off a ledge: you can still jump this long
#define DIGDASH_LEVEL_COLS 300    // every this many columns the cave gets meaner
#define DIGDASH_SWIPE_TICKS 8    // □: the swing is live this long…
#define DIGDASH_SWIPE_COOL 16    // …and can't swing again for this long
#define DIGDASH_BUFFER_MS 120     // a ✕ press this long before landing / a bounce still counts
#define DIGDASH_PULSE_MS 250      // a ←/→ press with no release info (keyboard / API) walks this long
#define DIGDASH_INVULN_MS 1500    // after losing a heart
#define DIGDASH_STUN_TICKS 140    // a beetle flipped by the swipe stays on its back this long
#define DIGDASH_GUARD_MS 900      // after game over, ✕ is ignored this long (panicked mashing)
#define DIGDASH_CHAIN_MAX 5       // coins are worth the bounce chain, up to this

typedef enum { DIGDASH_TITLE, DIGDASH_PLAYING, DIGDASH_PAUSED, DIGDASH_OVER } digdash_state_t;
typedef enum { THING_NONE, THING_SLIME, THING_BAT, THING_BEETLE, THING_SPITTER, THING_MOUND, THING_CRATE } digdash_kind_t;

// digdash_tick events (bits), turned into rumble by the app.
enum {
  DIGDASH_EV_START = 1,
  DIGDASH_EV_BOUNCE = 2,  // a pogo bounce
  DIGDASH_EV_COIN = 4,
  DIGDASH_EV_HURT = 8,    // you lost a heart
  DIGDASH_EV_SWIPE = 16,  // the shovel swipe hit something
  DIGDASH_EV_OVER = 32,
  DIGDASH_EV_JUMP = 64,
};

typedef struct {
  pad_kind_t kind;
  face_layout_t layout;
  button_t jump_role, swipe_role;  // which role the controller's jump / swipe buttons print as (0 = ✕ / ○)
} digdash_labels_t;

typedef struct {
  uint8_t kind;    // digdash_kind_t; THING_NONE = free slot
  int8_t hp;
  uint8_t flash;   // ticks to draw white (hit)
  uint8_t swing;   // the swipe that last hit it (one hit per swing)
  uint16_t stun;   // beetle on its back
  uint16_t t;      // ticks alive (animation, fire timer)
  int32_t x, y;    // x: world Q8 px; y: screen Q8 px (top-left)
  int32_t vx;      // world Q8 px per tick
  int16_t base_y;  // bats: the row they wave around
} digdash_thing_t;

typedef struct {
  int32_t x, y, vx, vy;  // world Q8 x, screen Q8 y (centre-ish, 2x2)
  uint8_t value;         // 0 = free
  uint8_t bounced;
  uint16_t age;
} digdash_coin_t;

typedef struct {
  int32_t x, y, vx;  // world Q8 x, screen Q8 y
  bool used, friendly;  // friendly = knocked back by your swipe: it hurts them now
} digdash_seed_t;

typedef struct {
  int16_t x, y;   // world px, screen px
  uint8_t age;    // 0 = free
  rgb_t c;
} digdash_puff_t;

typedef struct {
  digdash_state_t state;
  uint32_t rng, seed;
  uint32_t sim_t, steps;
  uint32_t scroll_q;  // Q8 world px under the screen's left edge (the camera: only ever moves forward)
  // the ground: first ground row per world column (0 = a pit), in a ring
  uint8_t floor_[DIGDASH_RING];
  uint32_t gen_col;   // first world column not generated yet
  uint8_t ground;     // the generator's current ground row
  uint8_t chunks;     // chunks generated (the first few are gentle)
  // you
  int32_t x, y, vy;   // x: world Q8; y: screen Q8 (top-left of the body)
  int8_t facing;      // +1 right, -1 left
  bool on_ground, pogo, jumping, jump_seen;  // jumping: rising from ✕ (a release cuts it); jump_seen: ✕ seen held
  uint8_t air;        // ticks since you left the ground (coyote time)
  uint8_t squash;     // ticks of squash left (landing / bouncing)
  uint8_t freeze;     // hit-stop ticks left after a bounce
  uint8_t knock;      // ticks of knock-back left after a hit
  bool started_ev;    // EV_START sent
  uint8_t swipe, swipe_cool, swing_id;  // the shovel swipe: ticks live, cooldown, which swing (one hit per swing)
  uint16_t walked;    // px walked (the leg animation)
  int chain, best_chain;
  int lives;
  uint32_t invuln_until;
  uint32_t jump_buf;  // ✕ pressed at (jump on landing / high bounce); 0 none
  // pools
  digdash_thing_t things[DIGDASH_THINGS];
  digdash_coin_t coins[DIGDASH_COINS];
  digdash_seed_t seeds[DIGDASH_SEEDS];
  digdash_puff_t puffs[DIGDASH_PUFFS];
  // score
  int score, best, bounces;
  bool new_best;
  uint32_t ended_at;
  // inputs
  uint32_t held;  // roles held (real controller)
  int16_t lx;
  uint32_t pulse_until[2];  // ← / → pulses from presses
} digdash_t;

// New run on the title screen (best kept).
void digdash_reset(digdash_t* g, uint32_t seed);
// A button went down (a role). Returns true if the game used it. BTN_CROSS jumps, BTN_CIRCLE or BTN_SQUARE swipes
// the shovel (either starts / restarts), ↓ in the air points the shovel down, ↑ lifts it, ←/→ walk, OPTIONS pauses.
// The app maps the controller's buttons by position first (bottom = swipe, right = jump).
bool digdash_press(digdash_t* g, button_t b, uint32_t now);
// What the real controller holds (roles) + the left stick x (-512..511). Keyboard / API: 0, 0.
void digdash_set_held(digdash_t* g, uint32_t held_roles, int lx, uint32_t now);
// Runs the game up to `now`; returns DIGDASH_EV_* bits.
int digdash_tick(digdash_t* g, uint32_t now);
void digdash_pause(digdash_t* g);  // PLAYING → PAUSED (no-op otherwise)
bool digdash_running(const digdash_t* g);
void digdash_render(const digdash_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, digdash_labels_t labels);

// Helpers (tests).
int digdash_floor_at(const digdash_t* g, int screen_x);  // ground row under this screen column (0 = pit)
void digdash_set_floor(digdash_t* g, int screen_x, int row);  // test hook: reshape the ground
int digdash_hero_sx(const digdash_t* g);                 // the hero's screen x (px)
int digdash_hero_sy(const digdash_t* g);                 // the hero's screen y (px, top)
int digdash_spawn(digdash_t* g, digdash_kind_t kind, int screen_x, int row);  // slot or -1; row ≤ 0 = on the ground
void digdash_clear(digdash_t* g);
void digdash_fill(digdash_t* g);                           // generate the ground ahead of the screen (each step does)                        // test hook: no things, coins or seeds
int digdash_alive(const digdash_t* g, digdash_kind_t kind);  // how many of this kind (0 = all kinds)
int digdash_coins_out(const digdash_t* g);
int digdash_shoot(digdash_t* g, int screen_x, int row);  // test hook: an enemy seed flying left; slot or -1
const char* digdash_kind_name(int kind);
