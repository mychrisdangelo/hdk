// WISP: a one-button cave flyer. Pure C (sim + unit tests + device). Design notes at the top of core/wisp.c.
//
// App-registry-shaped interface (like LANDER / DUSTRUN): reset(seed) / press(button, now) /
// set_held(roles, r2, now) + tick(now) → events / render(fb, now, prompt_waiting, labels). One static struct.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"
#include "core/padmap.h"
#include "core/ui/fb.h"

#define WISP_TICK_MS 25
#define WISP_W 64
#define WISP_FIELD_Y 7   // first row of the cave (rows 0..5 = the bar, row 6 = its rule)
#define WISP_FIELD_H (32 - WISP_FIELD_Y)
#define WISP_X 14        // the wisp's column on screen (it stays put; the cave scrolls)
#define WISP_RING 128    // cave columns kept (a power of two ≥ the screen + look-ahead)
#define WISP_MOTES 4
#define WISP_TRAIL 6

// Tuning, per 25 ms tick, Q8 px (256 = 1 px).
#define WISP_GRAVITY 10          // ≈ 61 px/s² down
#define WISP_THRUST 21           // full thrust: ≈ 67 px/s² up net
#define WISP_VMAX 330            // ≈ 50 px/s either way
#define WISP_SPEED0 100          // scroll at the start: ≈ 15.6 px/s…
#define WISP_SPEED_MAX 215       // …up to ≈ 33.6 px/s
#define WISP_SPEED_EVERY 14      // +1 Q8 of scroll per this many columns flown
#define WISP_GAP0 18             // cave height (open rows) at the start…
#define WISP_GAP_MIN 8           // …narrowing to this
#define WISP_GAP_EVERY 110       // one row narrower per this many columns
#define WISP_SPIKES_FROM 160     // no spikes before this column
#define WISP_PASS_MIN 6          // a spike always leaves at least this many open rows
#define WISP_COLS_PER_POINT 8    // distance score
#define WISP_MOTE_POINTS 10
#define WISP_PULSE_MS 160        // a press with no release info (keyboard / API) thrusts this long
#define WISP_GUARD_MS 700        // after a crash, ✕ is ignored this long (panicked mashing)

typedef enum { WISP_TITLE, WISP_PLAYING, WISP_PAUSED, WISP_OVER } wisp_state_t;

// wisp_tick events (bits), turned into rumble by the app.
enum { WISP_EV_START = 1, WISP_EV_MOTE = 2, WISP_EV_CRASH = 4, WISP_EV_FASTER = 8 };

typedef struct {
  pad_kind_t kind;
  face_layout_t layout;
} wisp_labels_t;

typedef struct {
  uint32_t col;  // world column
  uint8_t row;   // screen row
  bool alive;
} wisp_mote_t;

typedef struct {
  wisp_state_t state;
  uint32_t rng;
  // the cave: open rows top..bot (inclusive, screen rows) per world column, in a ring
  uint8_t top[WISP_RING], bot[WISP_RING];
  uint32_t gen_col;   // next world column to generate
  int16_t centre_q;   // Q4 row of the cave's middle (generator)
  int8_t drift;       // generator: current slope, rows per 4 columns
  uint32_t next_spike, next_mote;
  int8_t spike_len;    // the spike being built: rows (+ from the roof, - from the floor)…
  uint8_t spike_left;  // …and columns still to build
  wisp_mote_t motes[WISP_MOTES];
  // the flight
  uint32_t scroll_q;  // Q8 px scrolled (world column of the screen's left edge = scroll_q >> 8)
  int16_t speed;      // Q8 px per tick
  int32_t y, vy;      // Q8 px: the wisp's top row (it is 2x2)
  uint8_t trail[WISP_TRAIL];  // past rows, newest first (drawn behind it)
  uint32_t steps;
  int score, best, motes_got;
  bool new_best;
  uint32_t sim_t;     // time of the next physics step
  uint32_t ended_at;  // crash time (guard + the burst)
  int16_t crash_row;
  // inputs
  uint32_t held;          // roles held (real controller)
  uint16_t r2;            // analog trigger 0..PAD_TRIGGER_MAX
  bool thrust_seen;       // the held thrust button was seen down since the last press
  uint32_t thrust_until;  // pulse from a press
  bool thrusting;         // thrust on the last step (the glow)
} wisp_t;

// New run on the title screen (best kept). Builds the first screen of cave.
void wisp_reset(wisp_t* g, uint32_t seed);
// A button went down (a role). Returns true if the game used it. ✕ / ↑ fly (and start / restart), OPTIONS pauses.
bool wisp_press(wisp_t* g, button_t b, uint32_t now);
// What the real controller holds (roles) + R2 (0..PAD_TRIGGER_MAX, analog thrust). Keyboard / API: 0, 0.
void wisp_set_held(wisp_t* g, uint32_t held_roles, int r2, uint32_t now);
// Runs the physics up to `now`; returns WISP_EV_* bits.
int wisp_tick(wisp_t* g, uint32_t now);
void wisp_pause(wisp_t* g);  // PLAYING → PAUSED (no-op otherwise)
bool wisp_running(const wisp_t* g);
void wisp_render(const wisp_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, wisp_labels_t labels);

// Helpers (tests).
void wisp_fill(wisp_t* g);  // generate the cave up to the screen's right edge + look-ahead (done by tick)
uint32_t wisp_col(const wisp_t* g);                 // world column under the screen's left edge
bool wisp_open(const wisp_t* g, uint32_t col, int row);  // is this cell open cave?
int wisp_gap_for(uint32_t col);                     // the cave's height at this column (before spikes)
int wisp_speed_for(uint32_t col);                   // the scroll speed at this column
