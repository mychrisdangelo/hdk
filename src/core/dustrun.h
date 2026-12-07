// DUSTRUN: a night drive across a desert of mesas, against the clock. Pure C (sim + unit tests + device).
//
// 64x32 screen: a 7px bar (time left · speed · lap) over a pseudo-3D road: the track is a small const table of
// sections (curve + hill) in flash; each frame projects ~40 segments of 256 world units from the camera to the
// horizon (near to far, each strip filled row by row: sand, teal/white rumble strips, asphalt, lane dashes),
// then draws the scenery and the traffic far to near, clipped by the hills in front of them.
//
// Controls (roles, so a Switch pad works the same): hold ✕ (confirm), R2 or ↑ = throttle; □, L2 or ↓ = brake;
// ←/→ or the left stick = steer (the stick and the triggers are analog). Keyboard / API presses carry no
// release: they pulse (DUSTRUN_PULSE_MS). OPTIONS = pause / resume, ○ (back) = the PS menu (app.c pauses).
//
// Race: 3 lights, then 3 laps against a clock that starts at DUSTRUN_START_S. The mid-lap checkpoint and each
// lap line add time; the clock running out is game over. Curves push the car outward (more with speed²), the
// sand slows it, a car or a cactus bumps it. Best lap / best race are kept for the session.
//
// Physics: fixed 25 ms steps from the clock (40 Hz), integer maths only: same seed + same inputs = same race.
// App-registry-shaped interface: reset(seed) / press / set_held + tick → events / render(fb, now, "!", labels).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"
#include "core/padmap.h"
#include "core/ui/fb.h"

#define DUSTRUN_TICK_MS 25
#define DUSTRUN_SEG 256       // world units per segment
#define DUSTRUN_ONE 256       // Q8: car x, 256 = the road's edge (half a road width from the middle)
#define DUSTRUN_CARS 8        // traffic
#define DUSTRUN_LAPS 3
#define DUSTRUN_PLAYER_Z 480  // the car sits this far in front of the camera

// Tuning (per 25 ms tick). Speeds are Q8 world units per tick.
#define DUSTRUN_VMAX (84 * 256)            // ≈ 13 segments/s: a clean lap ≈ 29 s
#define DUSTRUN_ACCEL (DUSTRUN_VMAX / 150) // 0 → top in ≈ 3.8 s (a little slower near the top)
#define DUSTRUN_COAST (DUSTRUN_VMAX / 500) // off the throttle
#define DUSTRUN_BRAKE (DUSTRUN_VMAX / 50)  // top → 0 in 1.25 s
#define DUSTRUN_SAND_MAX (DUSTRUN_VMAX / 3)  // the most you get on the sand…
#define DUSTRUN_SAND_DRAG (DUSTRUN_VMAX / 60)  // …and how fast it takes the rest away
#define DUSTRUN_STEER 12          // Q8 x per tick at top speed, full lock (centre → edge in ≈ 0.5 s)
#define DUSTRUN_DRIFT 8           // outward push at top speed, per curve unit, in quarter Q8 x per tick (∝ speed²):
                                  // curve 8 needs ≈ 78% speed, curve 5 is flat out
#define DUSTRUN_X_MAX (DUSTRUN_ONE * 9 / 4)  // you can't leave the desert entirely
#define DUSTRUN_EDGE (DUSTRUN_ONE + 24)      // car centre past this = on the sand
#define DUSTRUN_CAR_LEN 160       // world units: bumper to bumper for collisions
#define DUSTRUN_CAR_HALF 120      // Q8 x: two cars overlap when their centres are closer than this
#define DUSTRUN_START_S 24        // seconds on the clock at the green light
#define DUSTRUN_CP_S 15           // added at the mid-lap checkpoint…
#define DUSTRUN_LAP_S 17          // …and at each lap line
#define DUSTRUN_LIGHT_TICKS 24    // countdown: each red light 0.6 s
#define DUSTRUN_PULSE_MS 400      // a press with no release info holds the throttle / brake this long
#define DUSTRUN_STEER_PULSE_MS 120  // …and a steering press this long
#define DUSTRUN_GUARD_MS 700      // after the finish / time up, ✕ is ignored this long (panicked mashing)

typedef enum {
  DUSTRUN_TITLE,      // the start screen: ✕ starts the lights
  DUSTRUN_COUNTDOWN,  // three red lights (ticks: pausing freezes it)
  DUSTRUN_RACING,
  DUSTRUN_PAUSED,     // from COUNTDOWN or RACING (paused_from)
  DUSTRUN_FINISHED,   // three laps done
  DUSTRUN_TIMEUP,     // the clock ran out: game over
} dustrun_state_t;

// dustrun_tick events (bits), turned into rumble by the app.
enum {
  DUSTRUN_EV_LIGHT = 1,      // a red light came on
  DUSTRUN_EV_GO = 2,         // green
  DUSTRUN_EV_CRASH = 4,      // hit a car
  DUSTRUN_EV_SCENERY = 8,    // hit a cactus / post on the sand
  DUSTRUN_EV_SAND = 16,      // on the sand at speed (repeats every DUSTRUN_SAND_EV_TICKS)
  DUSTRUN_EV_CHECKPOINT = 32,
  DUSTRUN_EV_LAP = 64,
  DUSTRUN_EV_FINISH = 128,
  DUSTRUN_EV_TIMEUP = 256,
};
#define DUSTRUN_SAND_EV_TICKS 8

// Banner under the bar for a moment (checkpoint, lap, last lap).
typedef enum { DUSTRUN_BAN_NONE, DUSTRUN_BAN_CHECK, DUSTRUN_BAN_LAP, DUSTRUN_BAN_FINAL } dustrun_banner_t;

typedef struct {
  int32_t pos;    // world units along the track, 0..track length
  int16_t x;      // Q8, like the player's
  int16_t speed;  // Q8 world units per tick
  uint8_t color;  // palette index
  uint8_t passed; // the player is in front of it (overtake counting)
} dustrun_car_t;

// How the controller prints its buttons (✕ vs A), for the on-screen hints.
typedef struct {
  pad_kind_t kind;
  face_layout_t layout;
} dustrun_labels_t;

typedef struct {
  dustrun_state_t state, paused_from;
  int32_t pos;      // player, world units along the track (0..dustrun_track_len())
  int32_t speed;    // Q8 world units per tick
  int32_t x;        // Q8 across the road: 0 = middle, ±256 = the edges
  int32_t bg_x;     // backdrop scroll, Q8 px (follows the curves)
  dustrun_car_t cars[DUSTRUN_CARS];
  int lap;          // 1..DUSTRUN_LAPS while racing
  bool cp_done;     // this lap's mid checkpoint passed
  int32_t time_left;  // ticks
  uint32_t race_ticks, lap_start;  // ticks since green, and at the start of this lap
  uint32_t last_lap, best_lap, best_race;  // ticks (0 = none); best_* survive reset (the session's)
  int countdown;    // ticks left in the lights
  dustrun_banner_t banner;
  int banner_ticks;
  uint32_t banner_value;  // lap time for DUSTRUN_BAN_LAP
  int bump_ticks;   // > 0: just hit something (the car shakes)
  int sand_ticks;   // ticks on the sand (rumble cadence)
  int overtakes;
  bool new_best;    // the finished race is the session's best
  uint32_t rng, sim_t, ended_at;
  uint32_t steps;   // physics steps this race (tests)
  // inputs
  uint32_t held;        // roles held (real controller), from dustrun_set_held
  int16_t stick;        // left stick -512..511 (dead zone applied)
  uint16_t gas_an, brake_an;  // analog triggers 0..1023
  uint32_t gas_until, brake_until, steer_until;  // pulses from presses
  int8_t steer_dir;     // the pulsed direction
  bool gas_seen, brake_seen;  // the held button was seen down since its press
} dustrun_t;

// New race on the title screen (best times kept).
void dustrun_reset(dustrun_t* g, uint32_t seed);
// A button went down (a role). Returns true if the game used it.
bool dustrun_press(dustrun_t* g, button_t b, uint32_t now);
// What the real controller holds right now (roles), the left stick x (-512..511) and the triggers (0..1023).
// Keyboard / API (no hold information): pass 0s — presses then pulse. Call before dustrun_tick.
void dustrun_set_held(dustrun_t* g, uint32_t held_roles, int stick_x, int r2, int l2, uint32_t now);
// Runs the physics up to `now`; returns DUSTRUN_EV_* bits.
int dustrun_tick(dustrun_t* g, uint32_t now);
// Pause from outside (the app, when a prompt or PS takes the screen). No-op unless running.
void dustrun_pause(dustrun_t* g);
bool dustrun_running(const dustrun_t* g);  // COUNTDOWN or RACING
void dustrun_render(const dustrun_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, dustrun_labels_t labels);

// Helpers (tests, render, app).
int32_t dustrun_track_len(void);           // world units in one lap
int dustrun_track_segs(void);
int dustrun_curve_at(int seg);             // curve of a segment (+ = bends right)
int32_t dustrun_height_at(int32_t pos);    // ground height at a track position (world units)
int dustrun_speed_kmh(int32_t speed);      // Q8 world units per tick → the number on the bar (0..240)
int dustrun_checkpoint_seg(void);          // the mid-lap checkpoint
