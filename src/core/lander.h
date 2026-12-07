// LANDER: set a little pixel ship down on a flat pad on a rugged moon. Pure C (sim + unit tests + device).
//
// 64x32 screen: a 7px bar (score · fuel gauge · vertical speed + drift) over a 24px field with stars, terrain
// and 2 landing pads (narrower pad = bigger multiplier, drawn in the rock under it).
//
// Controls (roles, so a Switch pad works the same): ✕ (confirm) or ↑ = main engine (hold; a press without a
// release, from the keyboard or the API, burns for LANDER_PULSE_MS), ←/→ or the left stick = rotate 15° (holding
// repeats), OPTIONS = pause / resume, ○ (back) = the PS menu (app.c pauses the game).
//
// Physics: fixed 25 ms steps from the clock (40 Hz), integer Q16 maths: same seed + same inputs = same game.
// Touchdown is safe when |vy| <= 5 px/s, |vx| <= 3 px/s, tilt <= 15° and both feet are on one pad; anything
// else is a crash. 3 ships per game; each level has less fuel, narrower pads, and wind from level 3.
//
// App-registry-shaped interface: reset(seed) / press(button, now) / set_held(...) + tick(now) → events /
// render(fb, now, prompt_waiting, labels). State is one static struct (no malloc).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"
#include "core/padmap.h"
#include "core/ui/fb.h"

#define LANDER_TICK_MS 25
#define LANDER_ONE 65536  // Q16: 1 px; velocities are Q16 px per tick
#define LANDER_FIELD_Y 8  // first row of the playfield (under the bar)
#define LANDER_W 64
#define LANDER_MAX_PADS 3
#define LANDER_STARS 14
#define LANDER_SHIPS 3
#define LANDER_ANGLE_MAX 6  // steps of 15°: -6 (on its left side) .. +6 (right side)

// Tuning (per 25 ms tick, Q16 px). 1 px/s = 1638 per tick.
#define LANDER_GRAVITY 128       // ≈ 3.1 px/s²
#define LANDER_THRUST 304        // ≈ 7.4 px/s² (2.4 g: hovers at ~42% throttle)
#define LANDER_SAFE_VY (5 * 1638)  // touchdown: ≤ 5 px/s down
#define LANDER_SAFE_VX (3 * 1638)  //            ≤ 3 px/s sideways
#define LANDER_SAFE_ANGLE 1      //            ≤ 15° tilt
#define LANDER_PULSE_MS 180      // a press with no release info burns this long
#define LANDER_ROT_DELAY_MS 220  // holding ←/→: first repeat after this…
#define LANDER_ROT_REPEAT_MS 110 // …then every this
#define LANDER_GUARD_MS 700      // after landing / crashing, ✕ is ignored this long (panicked mashing)

typedef enum { LANDER_READY, LANDER_PLAYING, LANDER_PAUSED, LANDER_LANDED, LANDER_CRASHED } lander_state_t;

// lander_tick events (bits), turned into rumble by the app.
enum { LANDER_EV_THRUST = 1, LANDER_EV_LANDED = 2, LANDER_EV_CRASHED = 4, LANDER_EV_EMPTY = 8 };

typedef struct {
  uint8_t x0, w, y, mult;  // columns x0..x0+w-1, surface row y, score multiplier
} lander_pad_t;

// How the controller prints its buttons (✕ vs A), for the on-screen hints.
typedef struct {
  pad_kind_t kind;
  face_layout_t layout;
} lander_labels_t;

typedef struct {
  int32_t x, y;    // Q16 px: centre of the ship's body
  int32_t vx, vy;  // Q16 px per tick (+y = down)
  int8_t angle;    // steps of 15°, + = leaning right (the engine pushes right)
  int16_t fuel, fuel_max;  // ticks of burn
  int32_t wind;    // Q16 px per tick², sideways
  uint8_t ground[LANDER_W];  // first rock row per column
  lander_pad_t pads[LANDER_MAX_PADS];
  int n_pads;
  uint8_t star_x[LANDER_STARS], star_y[LANDER_STARS];
  lander_state_t state;
  int level, ships, score, best, last_points;
  int landed_pad;    // index into pads after a landing, else -1
  uint32_t rng, level_seed;
  uint32_t sim_t;    // time of the next physics step
  uint32_t ended_at; // landed / crashed at (guard + explosion animation)
  int16_t crash_x, crash_y;
  // inputs
  uint32_t held;         // roles held (real controller), from lander_set_held
  bool thrust_seen;      // the held thrust button was seen down since the last press
  uint32_t thrust_until; // pulse from a press
  int8_t stick;          // left stick -1/0/+1
  int8_t rot_dir;        // -1/0/+1 rotation being held
  uint32_t rot_next;     // next auto-repeat
  bool thrusting;        // the engine burned on the last step (flame + EV_THRUST edge)
  bool empty_logged;
  uint32_t steps;        // physics steps this flight
} lander_t;

// New game (level 1, 3 ships, score 0; best kept). The first press of thrust launches.
void lander_reset(lander_t* g, uint32_t seed);
// A button went down (a role). Returns true if the game used it.
bool lander_press(lander_t* g, button_t b, uint32_t now);
// What the real controller is holding right now (roles) + the left stick (-1/0/+1). Call before lander_tick.
// Keyboard / API (no hold information): pass 0, 0 — presses then pulse.
void lander_set_held(lander_t* g, uint32_t held_roles, int stick_x, uint32_t now);
// Runs the physics up to `now`; returns LANDER_EV_* bits.
int lander_tick(lander_t* g, uint32_t now);
void lander_render(const lander_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, lander_labels_t labels);

// Helpers (tests, render).
int lander_speed_px_s(int32_t v);                   // Q16 per tick → whole px/s (toward zero)
int lander_pad_at(const lander_t* g, int cx);       // pad whose columns hold cx-2..cx+2 (both feet), else -1
int lander_pad_mult(int width);                     // score multiplier for a pad this wide
