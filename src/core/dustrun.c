#include "core/dustrun.h"

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "core/ui/btn.h"
#include "core/ui/text.h"

static const char* TAG = "dustrun";

// ---------------------------------------------------------------- the track (flash, not RAM)

// One lap of desert highway: sections of `len` segments that bend (`curve`, + = right) and climb or fall
// (`hill` × HILL_UNIT world units over the section, eased in and out). The hills add up to 0: a closed loop.
typedef struct {
  uint8_t len;
  int8_t curve, hill;
} section_t;
static const section_t TRACK[] = {
    {20, 0, 0},    // the start straight, under the gantry
    {25, 3, 0},    // a lazy right
    {15, 0, 20},   // up the first mesa…
    {15, 0, -20},  // …and over the blind crest
    {30, -5, 0},   // long left
    {10, 0, 0},    //
    {20, 6, 14},   // climbing right
    {20, -6, -14}, // falling left: the S
    {25, 0, 0},    // checkpoint straight
    {30, 8, 0},    // the big right-hander (lift!)
    {15, 0, -24},  // into the dry wash…
    {15, 0, 24},   // …and out
    {25, -4, 0},   //
    {20, 0, 10},   //
    {20, 3, -10},  //
    {30, -7, 0},   // the long left before home
    {20, 0, 0},    // home straight
};
#define N_SECTIONS ((int)(sizeof(TRACK) / sizeof(TRACK[0])))
#define TRACK_SEGS 355  // sum of TRACK[].len (a test checks)
#define TRACK_LEN ((int32_t)TRACK_SEGS * DUSTRUN_SEG)
#define CP_SEG 170       // start of the checkpoint straight
#define HILL_UNIT 48

int32_t dustrun_track_len(void) { return TRACK_LEN; }
int dustrun_track_segs(void) {
  int n = 0;
  for (int i = 0; i < N_SECTIONS; i++) n += TRACK[i].len;
  return n;
}
int dustrun_checkpoint_seg(void) { return CP_SEG; }

static int wrap_seg(int s) { return ((s % TRACK_SEGS) + TRACK_SEGS) % TRACK_SEGS; }
static int32_t wrap_pos(int32_t p) { return ((p % TRACK_LEN) + TRACK_LEN) % TRACK_LEN; }
// Signed distance a → b along the loop, in (-len/2, len/2].
static int32_t loop_delta(int32_t a, int32_t b) {
  int32_t d = wrap_pos(b - a);
  return d > TRACK_LEN / 2 ? d - TRACK_LEN : d;
}

// Section holding segment `seg`, how far into it, and the height where it starts.
static const section_t* locate(int seg, int* k, int32_t* base) {
  seg = wrap_seg(seg);
  int32_t h = 0;
  for (int i = 0; i < N_SECTIONS; i++) {
    if (seg < TRACK[i].len) {
      *k = seg;
      *base = h;
      return &TRACK[i];
    }
    seg -= TRACK[i].len;
    h += TRACK[i].hill * HILL_UNIT;
  }
  *k = 0;
  *base = 0;
  return &TRACK[0];
}

int dustrun_curve_at(int seg) {
  int k;
  int32_t b;
  return locate(seg, &k, &b)->curve;
}

// Ground height at the start of segment `seg`: smoothstep through each section's climb.
static int32_t seg_height(int seg) {
  int k;
  int32_t base;
  const section_t* s = locate(seg, &k, &base);
  int32_t t = (int32_t)k * 256 / s->len;          // 0..255
  int32_t e = t * t * (768 - 2 * t) / 65536;       // smoothstep, Q8
  return base + s->hill * HILL_UNIT * e / 256;
}

int32_t dustrun_height_at(int32_t pos) {
  pos = wrap_pos(pos);
  int seg = (int)(pos / DUSTRUN_SEG);
  int32_t f = pos % DUSTRUN_SEG, a = seg_height(seg), b = seg_height(seg + 1);
  return a + (b - a) * f / DUSTRUN_SEG;
}

int dustrun_speed_kmh(int32_t speed) { return (int)(speed * 240 / DUSTRUN_VMAX); }

// Roadside scenery, a pure function of the segment (nothing stored): what stands at its start, and where.
typedef enum { OBJ_NONE, OBJ_POST, OBJ_CACTUS, OBJ_SIGN, OBJ_ARCH_START, OBJ_ARCH_CP } obj_t;
static uint32_t hash32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}
static obj_t scenery(int seg, int* x) {
  seg = wrap_seg(seg);
  *x = 0;
  if (seg == 0) return OBJ_ARCH_START;
  if (seg == CP_SEG) return OBJ_ARCH_CP;
  int c = dustrun_curve_at(seg);
  if ((c >= 5 || c <= -5) && seg % 3 == 0) {  // chevron boards on the outside of the sharp bends
    *x = c > 0 ? -DUSTRUN_ONE * 3 / 2 : DUSTRUN_ONE * 3 / 2;
    return OBJ_SIGN;
  }
  if (seg % 4 == 0 || seg % 4 == 2) {  // reflector posts, alternating sides
    *x = seg % 4 == 0 ? DUSTRUN_ONE * 3 / 2 : -DUSTRUN_ONE * 3 / 2;
    return OBJ_POST;
  }
  uint32_t h = hash32((uint32_t)seg * 2654435761u);
  if (h % 3 == 0) {
    int d = DUSTRUN_ONE * 7 / 4 + (int)(h >> 8) % (DUSTRUN_ONE / 2);
    *x = (h & 0x80) ? d : -d;
    return OBJ_CACTUS;
  }
  return OBJ_NONE;
}
static int obj_radius(obj_t o) {  // Q8 x: the car's half width (64) + the object's
  return o == OBJ_CACTUS ? 64 + 36 : o == OBJ_NONE ? 0 : 64 + 14;
}
#define ARCH_POLE (DUSTRUN_ONE * 5 / 4)

// ---------------------------------------------------------------- reset / input

static uint32_t rnd(uint32_t* s) {  // xorshift32: deterministic per seed, no libc rand
  uint32_t x = *s ? *s : 0x9e3779b9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return *s = x;
}

#define GAS_BTNS (BTN_CROSS | BTN_R2 | BTN_UP)
#define BRAKE_BTNS (BTN_SQUARE | BTN_L2 | BTN_DOWN)
#define LANE (DUSTRUN_ONE * 2 / 3)

void dustrun_reset(dustrun_t* g, uint32_t seed) {
  uint32_t best_lap = g->best_lap, best_race = g->best_race;
  memset(g, 0, sizeof(*g));
  g->best_lap = best_lap;
  g->best_race = best_race;
  g->rng = seed ? seed : 1;
  g->state = DUSTRUN_TITLE;
  g->lap = 1;
  g->pos = TRACK_LEN - 2 * DUSTRUN_SEG;  // two segments behind the start gantry
  g->time_left = DUSTRUN_START_S * 40;
  for (int i = 0; i < DUSTRUN_CARS; i++) {
    dustrun_car_t* c = &g->cars[i];
    c->pos = wrap_pos(8 * DUSTRUN_SEG + i * (TRACK_LEN / DUSTRUN_CARS) + (int32_t)(rnd(&g->rng) % (4 * DUSTRUN_SEG)));
    c->x = (int16_t)(((int)(rnd(&g->rng) % 3) - 1) * LANE);
    c->speed = (int16_t)(DUSTRUN_VMAX * (32 + (int)(rnd(&g->rng) % 28)) / 100);
    c->color = (uint8_t)(rnd(&g->rng) % 6);
  }
  LOG_I(TAG, "new race (seed 0x%08x, %d segments, best lap %u, best race %u ticks)", (unsigned)seed, TRACK_SEGS,
        (unsigned)best_lap, (unsigned)best_race);
}

bool dustrun_running(const dustrun_t* g) { return g->state == DUSTRUN_COUNTDOWN || g->state == DUSTRUN_RACING; }

void dustrun_pause(dustrun_t* g) {
  if (!dustrun_running(g)) return;
  g->paused_from = g->state;
  g->state = DUSTRUN_PAUSED;
  g->gas_until = g->brake_until = g->steer_until = 0;
  LOG_I(TAG, "paused (lap %d, %d s left, %d km/h)", g->lap, (int)(g->time_left / 40), dustrun_speed_kmh(g->speed));
}

static void resume(dustrun_t* g, uint32_t now) {
  g->state = g->paused_from;
  g->sim_t = now;  // no catch-up for the time spent paused
  LOG_I(TAG, "resumed");
}

static void start_countdown(dustrun_t* g, uint32_t now) {
  g->state = DUSTRUN_COUNTDOWN;
  g->countdown = 3 * DUSTRUN_LIGHT_TICKS;
  g->sim_t = now;
  LOG_I(TAG, "lights (seed 0x%08x)", (unsigned)g->rng);
}

static bool ended(const dustrun_t* g) { return g->state == DUSTRUN_FINISHED || g->state == DUSTRUN_TIMEUP; }

bool dustrun_press(dustrun_t* g, button_t b, uint32_t now) {
  if (b == BTN_OPTIONS) {
    if (dustrun_running(g)) dustrun_pause(g);
    else if (g->state == DUSTRUN_PAUSED) resume(g, now);
    return true;
  }
  bool gas = (b & GAS_BTNS) != 0, brake = (b & BRAKE_BTNS) != 0;
  if (b == BTN_CROSS && ended(g)) {
    if ((int32_t)(now - g->ended_at) < DUSTRUN_GUARD_MS) return true;  // don't skip the result by mashing
    LOG_I(TAG, "again (%s)", g->state == DUSTRUN_FINISHED ? "after the finish" : "after time up");
    dustrun_reset(g, g->rng ^ now);
    start_countdown(g, now);
    return true;
  }
  if (g->state == DUSTRUN_PAUSED) {
    if (b == BTN_CROSS) {  // ✕ resumes too (coming back from the menu)
      resume(g, now);
      return true;
    }
    return false;
  }
  if (g->state == DUSTRUN_TITLE && b == BTN_CROSS) {
    start_countdown(g, now);
    return true;
  }
  if (!dustrun_running(g)) return false;
  if (gas) {
    g->gas_until = now + DUSTRUN_PULSE_MS;
    g->gas_seen = false;
    return true;
  }
  if (brake) {
    g->brake_until = now + DUSTRUN_PULSE_MS;
    g->brake_seen = false;
    return true;
  }
  if (b == BTN_LEFT || b == BTN_RIGHT) {
    g->steer_dir = (int8_t)(b == BTN_LEFT ? -1 : 1);
    g->steer_until = now + DUSTRUN_STEER_PULSE_MS;
    return true;
  }
  return false;
}

void dustrun_set_held(dustrun_t* g, uint32_t held, int stick_x, int r2, int l2, uint32_t now) {
  (void)now;
  g->held = held;
  int dz = PAD_AXIS_MAX / 6;  // dead zone
  g->stick = (int16_t)(stick_x > dz ? stick_x : stick_x < -dz ? stick_x : 0);
  g->gas_an = (uint16_t)(r2 < 0 ? 0 : r2 > PAD_TRIGGER_MAX ? PAD_TRIGGER_MAX : r2);
  g->brake_an = (uint16_t)(l2 < 0 ? 0 : l2 > PAD_TRIGGER_MAX ? PAD_TRIGGER_MAX : l2);
  // the real button came up: end its press pulse at once (keyboard / API presses never show as held)
  if (held & GAS_BTNS) g->gas_seen = true;
  else if (g->gas_seen) g->gas_seen = false, g->gas_until = 0;
  if (held & BRAKE_BTNS) g->brake_seen = true;
  else if (g->brake_seen) g->brake_seen = false, g->brake_until = 0;
  if (held & (BTN_LEFT | BTN_RIGHT)) g->steer_until = 0;  // the d-pad is held: it steers by itself
}

// ---------------------------------------------------------------- physics

static bool pulsing(uint32_t until, uint32_t t) { return until && (int32_t)(t - until) < 0; }

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// Throttle / brake 0..256 and steering -256..256 right now.
static void controls(const dustrun_t* g, uint32_t t, int* gas, int* brake, int* steer) {
  *gas = (g->held & GAS_BTNS) || pulsing(g->gas_until, t) ? 256 : g->gas_an / 4;
  *brake = (g->held & BRAKE_BTNS) || pulsing(g->brake_until, t) ? 256 : g->brake_an / 4;
  if (g->held & BTN_LEFT) *steer = -256;
  else if (g->held & BTN_RIGHT) *steer = 256;
  else if (pulsing(g->steer_until, t)) *steer = g->steer_dir * 256;
  else *steer = clampi(g->stick * 256 / (PAD_AXIS_MAX * 5 / 6), -256, 256);  // full lock a bit before the end
}

static int finish(dustrun_t* g, uint32_t t) {
  g->ended_at = t;
  g->speed = 0;
  g->state = DUSTRUN_FINISHED;
  g->new_best = !g->best_race || g->race_ticks < g->best_race;
  if (g->new_best) g->best_race = g->race_ticks;
  LOG_I(TAG, "FINISH in %u ticks (%u.%u s)%s, %d overtakes, %d s to spare", (unsigned)g->race_ticks,
        (unsigned)(g->race_ticks / 40), (unsigned)(g->race_ticks % 40 / 4), g->new_best ? " - session best" : "",
        g->overtakes, (int)(g->time_left / 40));
  return DUSTRUN_EV_FINISH;
}

static void banner(dustrun_t* g, dustrun_banner_t b, uint32_t v) {
  g->banner = b;
  g->banner_value = v;
  g->banner_ticks = 60;
}

// The player crossed into segment `seg`: scenery, checkpoint, lap line.
static int crossed(dustrun_t* g, int seg, uint32_t t) {
  int ev = 0, ox;
  obj_t o = scenery(seg, &ox);
  if (o == OBJ_ARCH_START || o == OBJ_ARCH_CP) {  // only its poles stand on the sand
    ox = g->x >= 0 ? ARCH_POLE : -ARCH_POLE;
    o = OBJ_POST;
  }
  int d = g->x - ox;
  if (o != OBJ_NONE && d < obj_radius(o) && d > -obj_radius(o)) {
    LOG_I(TAG, "hit a %s at segment %d (%d km/h)", o == OBJ_CACTUS ? "cactus" : o == OBJ_SIGN ? "sign" : "post", seg,
          dustrun_speed_kmh(g->speed));
    g->speed /= 5;
    g->bump_ticks = 16;
    g->x += d >= 0 ? 24 : -24;  // bounced off it
    ev |= DUSTRUN_EV_SCENERY;
  }
  if (seg == CP_SEG && !g->cp_done) {
    g->cp_done = true;
    g->time_left += DUSTRUN_CP_S * 40;
    banner(g, DUSTRUN_BAN_CHECK, DUSTRUN_CP_S);
    LOG_I(TAG, "checkpoint (lap %d): +%d s → %d s left", g->lap, DUSTRUN_CP_S, (int)(g->time_left / 40));
    ev |= DUSTRUN_EV_CHECKPOINT;
  }
  if (seg == 0 && g->cp_done) {  // the lap line (only after this lap's checkpoint: the start doesn't count)
    g->last_lap = g->race_ticks - g->lap_start;
    g->lap_start = g->race_ticks;
    g->cp_done = false;
    bool best = !g->best_lap || g->last_lap < g->best_lap;
    if (best) g->best_lap = g->last_lap;
    LOG_I(TAG, "lap %d in %u ticks (%u.%u s)%s", g->lap, (unsigned)g->last_lap, (unsigned)(g->last_lap / 40),
          (unsigned)(g->last_lap % 40 / 4), best ? " - best lap" : "");
    if (g->lap >= DUSTRUN_LAPS) return ev | finish(g, t);
    g->lap++;
    g->time_left += DUSTRUN_LAP_S * 40;
    banner(g, g->lap == DUSTRUN_LAPS ? DUSTRUN_BAN_FINAL : DUSTRUN_BAN_LAP, g->last_lap);
    ev |= DUSTRUN_EV_LAP;
  }
  return ev;
}

static int traffic(dustrun_t* g) {
  int ev = 0;
  for (int i = 0; i < DUSTRUN_CARS; i++) {
    dustrun_car_t* c = &g->cars[i];
    c->pos = wrap_pos(c->pos + (c->speed >> 8));
    int32_t dz = loop_delta(g->pos, c->pos);
    int dx = c->x - (int)g->x;
    bool side = dx < DUSTRUN_CAR_HALF && dx > -DUSTRUN_CAR_HALF;
    if (side && dz >= 0 && dz < DUSTRUN_CAR_LEN && g->speed > c->speed) {  // rear-ended it
      LOG_I(TAG, "crash into car %d at %d km/h (it does %d), lap %d", i, dustrun_speed_kmh(g->speed),
            dustrun_speed_kmh(c->speed), g->lap);
      g->speed = c->speed * 2 / 3;
      g->pos = wrap_pos(c->pos - DUSTRUN_CAR_LEN);
      g->x += dx >= 0 ? -32 : 32;  // glance off to the side
      g->bump_ticks = 16;
      ev |= DUSTRUN_EV_CRASH;
      dz = DUSTRUN_CAR_LEN;
    } else if (side && dz < 0 && dz > -DUSTRUN_CAR_LEN) {  // it caught you up (you're slow): it waits behind
      c->pos = wrap_pos(g->pos - DUSTRUN_CAR_LEN);
      dz = -DUSTRUN_CAR_LEN;
    }
    uint8_t passed = dz < 0;
    if (passed != c->passed) {
      g->overtakes += passed ? 1 : -1;
      c->passed = passed;
    }
  }
  return ev;
}

static int step(dustrun_t* g, uint32_t t) {
  int ev = 0;
  g->steps++;
  if (g->state == DUSTRUN_COUNTDOWN) {
    if (g->countdown % DUSTRUN_LIGHT_TICKS == 0) ev |= DUSTRUN_EV_LIGHT;
    if (--g->countdown <= 0) {
      g->state = DUSTRUN_RACING;
      LOG_I(TAG, "GO: %d s on the clock", (int)(g->time_left / 40));
      ev |= DUSTRUN_EV_GO;
    }
    return ev;
  }
  g->race_ticks++;
  if (g->banner_ticks > 0 && --g->banner_ticks == 0) g->banner = DUSTRUN_BAN_NONE;
  if (g->bump_ticks > 0) g->bump_ticks--;
  int gas, brake, steer;
  controls(g, t, &gas, &brake, &steer);
  int32_t v = g->speed;
  const int32_t V = DUSTRUN_VMAX;
  if (brake) v -= DUSTRUN_BRAKE * brake / 256;
  else if (gas) {  // a half-pulled trigger holds about half speed
    int32_t cap = V * gas / 256;
    if (v < cap) {
      v += DUSTRUN_ACCEL * (2 * V - v) / V;  // pulls hard low down, less near the top
      if (v > cap) v = cap;
    } else if (v > cap) {
      v -= DUSTRUN_COAST;
      if (v < cap) v = cap;
    }
  } else {
    v -= DUSTRUN_COAST;
  }
  bool sand = g->x > DUSTRUN_EDGE || g->x < -DUSTRUN_EDGE;
  if (sand && v > DUSTRUN_SAND_MAX) {
    v -= DUSTRUN_SAND_DRAG;
    if (v < DUSTRUN_SAND_MAX) v = DUSTRUN_SAND_MAX;
  }
  g->speed = v < 0 ? 0 : v > V ? V : v;
  if (sand && g->speed > DUSTRUN_SAND_MAX / 2) {
    if (g->sand_ticks++ % DUSTRUN_SAND_EV_TICKS == 0) ev |= DUSTRUN_EV_SAND;
    if (g->sand_ticks == 1) LOG_I(TAG, "on the sand at %d km/h", dustrun_speed_kmh(g->speed));
  } else {
    g->sand_ticks = 0;
  }
  // steering (a little even when slow, so you can always get off the sand) and the curve's outward push
  int seg = (int)(g->pos / DUSTRUN_SEG), c = dustrun_curve_at(seg);
  int32_t s = g->speed;
  if (s > 0) g->x += DUSTRUN_STEER * steer * (s * 7 / 8 + V / 8) / V / 256;
  g->x -= (int32_t)((int64_t)c * DUSTRUN_DRIFT * s / V * s / V / 4);
  g->x = clampi((int)g->x, -DUSTRUN_X_MAX, DUSTRUN_X_MAX);
  g->bg_x += c * s * 16 / V;
  // forward
  int32_t adv = s;
  int32_t old = g->pos;
  g->pos = wrap_pos(g->pos + (adv >> 8));
  int now_seg = (int)(g->pos / DUSTRUN_SEG);
  if (now_seg != (int)(old / DUSTRUN_SEG)) ev |= crossed(g, now_seg, t);
  if (g->state != DUSTRUN_RACING) return ev;
  ev |= traffic(g);
  if (--g->time_left <= 0) {
    g->time_left = 0;
    g->state = DUSTRUN_TIMEUP;
    g->ended_at = t;
    g->speed = 0;
    LOG_I(TAG, "TIME UP on lap %d (segment %d, %d overtakes): game over", g->lap, now_seg, g->overtakes);
    ev |= DUSTRUN_EV_TIMEUP;
  }
  return ev;
}

int dustrun_tick(dustrun_t* g, uint32_t now) {
  if (!dustrun_running(g)) return 0;
  int ev = 0;
  for (int n = 0; n < 8 && (int32_t)(now - g->sim_t) >= 0 && dustrun_running(g); n++) {
    ev |= step(g, g->sim_t);
    g->sim_t += DUSTRUN_TICK_MS;
  }
  if (dustrun_running(g) && (int32_t)(now - g->sim_t) >= 0) g->sim_t = now + DUSTRUN_TICK_MS;  // stalled: no fast-forward
  return ev;
}

// ---------------------------------------------------------------- render

#define TOP 7          // first row under the bar
#define HOR 15         // horizon row on the flat
#define CAM_H 256      // camera height over the ground (world units)
#define PROJ 26        // px × world units: screen = world × PROJ / z
#define ROAD_W 400     // half the road's width (world units)
#define CURVE_K 4      // world units of bend per curve unit per segment²
#define DRAW 40        // segments drawn
#define ZMIN 24

// Projected segment boundaries for this frame. Static (not on the shell task's small stack): 42 × 8 bytes.
typedef struct {
  int16_t x, y, w, clip;  // road centre / row / half width (px); rows a sprite here may use (< clip)
} proj_t;
static proj_t P[DRAW + 1];

static const rgb_t C_BAR = {14, 8, 30}, C_FOG = {70, 34, 84};
static int clamp16(int32_t v) { return v < -2000 ? -2000 : v > 2000 ? 2000 : (int)v; }

static rgb_t mix(rgb_t a, rgb_t b, int f) {  // f 0..256 toward b
  return rgb((uint8_t)(a.r + (b.r - a.r) * f / 256), (uint8_t)(a.g + (b.g - a.g) * f / 256),
             (uint8_t)(a.b + (b.b - a.b) * f / 256));
}

static void hline(fb_t* fb, int x0, int x1, int y, rgb_t c) {  // [x0, x1)
  if (x0 < 0) x0 = 0;
  if (x1 > 64) x1 = 64;
  for (int x = x0; x < x1; x++) fb_px(fb, x, y, c);
}

// Far mesas (period 64) and the near ridge, heights in px over the horizon.
static const uint8_t MESA[64] = {0, 0, 1, 1, 4, 5, 5, 5, 5, 5, 4, 2, 1, 0, 0, 0, 1, 1, 2, 2, 2, 6, 6, 6,
                                 6, 3, 2, 1, 1, 0, 0, 0, 0, 2, 3, 3, 3, 3, 3, 2, 1, 1, 1, 0, 0, 3, 4, 4,
                                 4, 4, 4, 4, 4, 4, 3, 1, 1, 0, 0, 0, 0, 1, 1, 0};

static __attribute__((noinline)) void draw_sky(const dustrun_t* g, fb_t* fb, uint32_t now) {
  for (int y = TOP; y <= HOR; y++) hline(fb, 0, 64, y, mix(rgb(10, 6, 34), rgb(128, 52, 112), (y - TOP) * (y - TOP) * 256 / ((HOR - TOP) * (HOR - TOP))));
  static const uint8_t SX[] = {3, 11, 22, 29, 37, 57, 61, 17}, SY[] = {8, 10, 7, 9, 8, 10, 7, 11};
  for (int i = 0; i < 8; i++) {
    uint8_t v = (now / 500 + (uint32_t)i * 3) % 7 == 0 ? 60 : 150;
    fb_px(fb, SX[i], SY[i], rgb(v, v, (uint8_t)(v + 30)));
  }
  int sh = (int)(g->bg_x >> 8);  // px the curves have turned us
  int mx = ((46 - sh / 8) % 64 + 64) % 64;  // the moon barely moves
  rgb_t moon = rgb(250, 236, 190);
  fb_rect(fb, mx, 8, 3, 1, moon);
  fb_rect(fb, mx - 1, 9, 5, 2, moon);
  fb_rect(fb, mx, 11, 3, 1, moon);
  fb_px(fb, mx + 1, 9, rgb(214, 196, 150));
  for (int x = 0; x < 64; x++) {
    int far = MESA[((x + sh / 3) % 64 + 64) % 64];
    for (int k = 0; k < far; k++) fb_px(fb, x, HOR - k, rgb(52, 20, 58));
    int xx = ((x + sh) % 64 + 64) % 64;  // the near ridge: a lazy wave
    int near = (xx * 5 % 64 < 30 ? 1 : 0) + (xx % 21 < 8 ? 1 : 0);
    for (int k = 0; k < near; k++) fb_px(fb, x, HOR - k, rgb(28, 10, 30));
  }
  for (int y = HOR + 1; y < 32; y++) hline(fb, 0, 64, y, rgb(46, 26, 34));  // the desert floor far away
}

// Projects the boundaries of the DRAW segments in front of the camera into P (near → far).
static void project(const dustrun_t* g) {
  int32_t cam = wrap_pos(g->pos - DUSTRUN_PLAYER_Z);
  int base = (int)(cam / DUSTRUN_SEG), frac = (int)(cam % DUSTRUN_SEG);
  int32_t cam_y = dustrun_height_at(g->pos) + CAM_H;
  int32_t cam_x = g->x * ROAD_W / DUSTRUN_ONE;
  int32_t cx = 0, dcx = -dustrun_curve_at(base) * CURVE_K * frac / DUSTRUN_SEG, cx_p = 0;
  for (int n = 0; n <= DRAW; n++) {
    int32_t z = (int32_t)n * DUSTRUN_SEG - frac;
    if (z < ZMIN) z = ZMIN;
    P[n].y = (int16_t)clamp16(HOR + (cam_y - seg_height(base + n)) * PROJ / z);
    P[n].x = (int16_t)clamp16((cx - cam_x) * PROJ / z);
    P[n].w = (int16_t)clamp16(ROAD_W * PROJ / z);
    int32_t z2 = z + DUSTRUN_SEG;
    if (z <= DUSTRUN_PLAYER_Z && z2 > DUSTRUN_PLAYER_Z) cx_p = cx + dcx * (DUSTRUN_PLAYER_Z - z) / DUSTRUN_SEG;
    cx += dcx;
    dcx += dustrun_curve_at(base + n) * CURVE_K;
  }
  // Look along the road at the car (not the camera): the road under the car is centred on the screen.
  int shift = (int)(cx_p * PROJ / DUSTRUN_PLAYER_Z);
  for (int n = 0; n <= DRAW; n++) P[n].x = (int16_t)clamp16(32 + P[n].x - shift);
}

static __attribute__((noinline)) void draw_road(const dustrun_t* g, fb_t* fb) {
  int32_t cam = wrap_pos(g->pos - DUSTRUN_PLAYER_Z);
  int base = (int)(cam / DUSTRUN_SEG);
  int maxy = 32;
  for (int n = 0; n < DRAW; n++) {
    P[n].clip = (int16_t)maxy;
    const proj_t *a = &P[n], *b = &P[n + 1];  // a near, b far
    if (b->y >= maxy) continue;
    int seg = wrap_seg(base + n), phase = (seg / 2) & 1, fog = n < 14 ? 0 : (n - 14) * 200 / (DRAW - 14);
    rgb_t sand = mix(phase ? rgb(112, 70, 44) : rgb(98, 60, 38), C_FOG, fog);
    rgb_t road = mix(phase ? rgb(62, 60, 76) : rgb(54, 52, 68), C_FOG, fog);
    rgb_t kerb = mix(phase ? rgb(0, 200, 180) : rgb(230, 230, 236), C_FOG, fog);
    rgb_t dash = mix(rgb(236, 206, 96), C_FOG, fog);
    int y0 = b->y < TOP ? TOP : b->y, y1 = a->y < maxy ? a->y : maxy, dy = a->y - b->y;
    for (int y = y0; y < y1; y++) {
      int k = dy > 0 ? y - b->y : 0;
      int x = dy > 0 ? b->x + (a->x - b->x) * k / dy : b->x;
      int w = dy > 0 ? b->w + (a->w - b->w) * k / dy : b->w;
      hline(fb, 0, 64, y, sand);
      if (seg == 0) {  // the start line: a chequered band
        for (int px = x - w; px < x + w; px++) fb_px(fb, px, y, ((px - x + w) * 4 / (2 * w + 1) + y) % 2 ? rgb(230, 230, 236) : rgb(20, 20, 26));
        continue;
      }
      hline(fb, x - w, x + w + 1, y, road);
      int rw = w / 7 + 1;
      if (w >= 2) {
        hline(fb, x - w - rw + 1, x - w + 1, y, kerb);
        hline(fb, x + w, x + w + rw, y, kerb);
      }
      if (!phase && w >= 6) {  // lane dashes: three lanes
        int lw = w / 20 + 1, l = w / 3;
        hline(fb, x - l - lw / 2, x - l - lw / 2 + lw, y, dash);
        hline(fb, x + l - lw / 2, x + l - lw / 2 + lw, y, dash);
      }
      if (seg == CP_SEG) hline(fb, x - w, x + w + 1, y, mix(rgb(0, 200, 180), C_FOG, fog));  // checkpoint line
    }
    maxy = b->y;
  }
}

// A sprite drawn from a small master bitmap scaled to tw × th (nearest pixel), bottom-centre at (cx, yb), only
// on rows TOP ≤ y < clip. Palette: '.' clear, others through pal().
typedef rgb_t (*pal_fn)(char ch, int arg);
static void sprite(fb_t* fb, const char* const* m, int mw, int mh, int cx, int yb, int tw, int th, pal_fn pal, int arg,
                   int clip) {
  if (tw < 1 || th < 1) return;
  int x0 = cx - tw / 2, y0 = yb - th;
  for (int j = 0; j < th; j++) {
    int y = y0 + j;
    if (y < TOP || y >= clip || y >= 32) continue;
    const char* row = m[j * mh / th];
    for (int i = 0; i < tw; i++) {
      int x = x0 + i;
      if (x < 0 || x >= 64) continue;
      char ch = row[i * mw / tw];
      if (ch != '.') fb_px(fb, x, y, pal(ch, arg));
    }
  }
}

static const rgb_t CAR_BODY[6] = {{150, 80, 255}, {110, 220, 60}, {214, 214, 226}, {60, 120, 255}, {236, 206, 40}, {255, 90, 170}};
static rgb_t car_pal(char ch, int color) {
  rgb_t b = CAR_BODY[color % 6];
  switch (ch) {
    case 'b': return b;
    case 'd': return rgb_dim(b, 55);
    case 'w': return rgb(30, 34, 60);
    case 'r': return rgb(255, 34, 34);
    case 'k': return rgb(18, 16, 22);
    default: return b;
  }
}
static const char* const CAR[] = {
    "...dddddd...",
    "..dwwwwwwd..",
    ".bbbbbbbbbb.",
    "brrbbbbbbrrb",
    "bbbbkkkkbbbb",
    "kkk......kkk",
};

static rgb_t scen_pal(char ch, int arg) {
  (void)arg;
  switch (ch) {
    case 'g': return rgb(40, 150, 70);    // cactus
    case 'G': return rgb(24, 96, 46);
    case 'p': return rgb(220, 220, 228);  // post
    case 'r': return rgb(255, 60, 40);    // reflector
    case 'y': return rgb(255, 170, 20);   // sign board
    case 'k': return rgb(30, 20, 10);
    case 's': return rgb(120, 110, 100);  // sign leg
    default: return rgb(255, 0, 255);
  }
}
static const char* const CACTUS[] = {
    "...g...", "...gG..", "g..gG..", "gG.gG.g", "gGggG.g", ".GgGGgg", "...gG..", "...gG..", "...gG..",
};
static const char* const POST[] = {"p", "r", "p", "p", "p", "p"};
static const char* const SIGN_R[] = {"yyyyyyy", "yky.yky", "y.kyk.y", "yky.yky", "yyyyyyy", "...s...", "...s..."};
static const char* const SIGN_L[] = {"yyyyyyy", "yky.yky", "yk.yk.y", "yky.yky", "yyyyyyy", "...s...", "...s..."};

static void draw_arch(fb_t* fb, const proj_t* p, bool start, uint32_t now) {
  int w = p->w, h = w + w / 4, pole = w * 5 / 4, bar = w / 8 + 1;
  if (w < 1) return;
  rgb_t pc = rgb(150, 150, 160);
  for (int side = -1; side <= 1; side += 2) {
    int x = p->x + side * pole;
    for (int y = p->y - h; y < p->y; y++)
      if (y >= TOP && y < p->clip) {
        fb_px(fb, x, y, pc);
        if (w >= 12) fb_px(fb, x + side, y, rgb(90, 90, 100));
      }
  }
  for (int y = p->y - h; y < p->y - h + bar; y++) {
    if (y < TOP || y >= p->clip) continue;
    for (int x = p->x - pole; x <= p->x + pole; x++) {
      rgb_t c;
      if (start) c = ((x - p->x + 64) / 2 + y) % 2 ? rgb(230, 230, 236) : rgb(20, 20, 26);  // chequered
      else c = (x + (int)(now / 120)) % 6 < 3 ? rgb(0, 200, 180) : rgb(0, 110, 100);    // checkpoint: running lights
      fb_px(fb, x, y, c);
    }
  }
}

static void draw_scenery(fb_t* fb, int seg, const proj_t* p, uint32_t now) {
  int ox;
  obj_t o = scenery(seg, &ox);
  if (o == OBJ_NONE || p->y < TOP || (o == OBJ_POST && p->w < 3)) return;  // far posts would only be noise
  if (o == OBJ_ARCH_START || o == OBJ_ARCH_CP) {
    draw_arch(fb, p, o == OBJ_ARCH_START, now);
    return;
  }
  int x = p->x + ox * p->w / DUSTRUN_ONE, w = p->w;
  if (o == OBJ_CACTUS) sprite(fb, CACTUS, 7, 9, x, p->y, w * 7 / 10 + (w > 2), w + 1, scen_pal, 0, p->clip);
  else if (o == OBJ_POST) sprite(fb, POST, 1, 6, x, p->y, 1 + (w >= 16), w / 3 + 1, scen_pal, 0, p->clip);
  else sprite(fb, ox < 0 ? SIGN_R : SIGN_L, 7, 7, x, p->y, w * 4 / 10 + 1, w * 4 / 10 + 1, scen_pal, 0, p->clip);
}

static __attribute__((noinline)) void draw_things(const dustrun_t* g, fb_t* fb, uint32_t now) {
  int32_t cam = wrap_pos(g->pos - DUSTRUN_PLAYER_Z);
  int base = (int)(cam / DUSTRUN_SEG), frac = (int)(cam % DUSTRUN_SEG);
  for (int n = DRAW - 1; n >= 1; n--) {  // far → near, each clipped by the road in front of it
    draw_scenery(fb, base + n, &P[n], now);
    for (int i = 0; i < DUSTRUN_CARS; i++) {
      const dustrun_car_t* c = &g->cars[i];
      int32_t d = wrap_pos(c->pos - cam) + frac;  // from the start of segment `base`
      if (d / DUSTRUN_SEG != n) continue;
      int f = (int)(d % DUSTRUN_SEG);
      const proj_t *a = &P[n], *b = &P[n + 1];
      int x = a->x + (b->x - a->x) * f / DUSTRUN_SEG, y = a->y + (b->y - a->y) * f / DUSTRUN_SEG;
      int w = a->w + (b->w - a->w) * f / DUSTRUN_SEG;
      int cw = w * 9 / 16 + 1;
      sprite(fb, CAR, 12, 6, x + c->x * w / DUSTRUN_ONE, y, cw, cw / 2 + 1, car_pal, c->color, a->clip);
    }
  }
}

static rgb_t me_pal(char ch, int arg) {
  (void)arg;
  switch (ch) {
    case 'o': return rgb(255, 122, 26);   // body
    case 'O': return rgb(180, 70, 10);
    case 'w': return rgb(40, 60, 90);
    case 'r': return rgb(255, 30, 40);
    case 'R': return rgb(255, 200, 200);  // brake lights on
    case 'k': return rgb(16, 14, 20);
    case 'e': return rgb(120, 110, 120);  // exhaust
    default: return rgb(255, 0, 255);
  }
}
static const char* const ME[] = {
    "kkkkkkkkkkkkk",
    ".k..owwwo..k.",
    ".ooooooooooo.",
    "orrrOoooOrrro",
    "OOOOOekeOOOOO",
    "kkk.......kkk",
};
static const char* const ME_BRAKE[] = {
    "kkkkkkkkkkkkk",
    ".k..owwwo..k.",
    ".ooooooooooo.",
    "oRRROoooORRRo",
    "OOOOOekeOOOOO",
    "kkk.......kkk",
};

static __attribute__((noinline)) void draw_me(const dustrun_t* g, fb_t* fb, uint32_t now) {
  int gas, brake, steer;
  controls(g, now, &gas, &brake, &steer);
  int shake = g->bump_ticks > 0 ? ((g->bump_ticks / 2) % 2 ? 1 : -1) : 0;
  bool sand = (g->x > DUSTRUN_EDGE || g->x < -DUSTRUN_EDGE) && g->speed > 0;
  int bounce = sand && (now / 75) % 2 ? 1 : 0;  // the sand shakes it
  int lean = steer > 64 ? 1 : steer < -64 ? -1 : 0;
  bool braking = brake && dustrun_running(g);
  sprite(fb, braking ? ME_BRAKE : ME, 13, 6, 32 + shake + lean * (g->speed > 0), 32 - bounce, 13, 6, me_pal, 0, 32);
  if (sand && (now / 50) % 2)  // dust thrown up behind the wheels
    for (int i = 0; i < 3; i++) fb_px(fb, 26 + (int)((now / 50 + (uint32_t)i * 5) % 13), 30 - i % 2, rgb(150, 110, 70));
}

static void fmt_time(char* s, size_t n, uint32_t ticks) {  // m:ss.t
  uint32_t tenths = ticks / 4;
  snprintf(s, n, "%u:%02u.%u", (unsigned)(tenths / 600), (unsigned)(tenths / 10 % 60), (unsigned)(tenths % 10));
}

static __attribute__((noinline)) void draw_bar(const dustrun_t* g, fb_t* fb, uint32_t now, bool prompt_waiting) {
  char s[16];
  fb_rect(fb, 0, 0, 64, TOP, C_BAR);
  int secs = (int)((g->time_left + 39) / 40);
  bool low = secs <= 9 && g->state == DUSTRUN_RACING;
  rgb_t tc = low ? ((now / 250) % 2 ? rgb(255, 60, 50) : rgb(120, 20, 20)) : rgb(255, 220, 90);
  snprintf(s, sizeof(s), "%d", secs > 99 ? 99 : secs);
  text_draw(fb, 1, 1, s, tc);
  // speed: a number and a little bar under it that fills to the top
  int kmh = dustrun_speed_kmh(g->speed);
  snprintf(s, sizeof(s), "%d", kmh);
  text_draw(fb, 27 - text_width(s), 1, s, rgb(230, 230, 240));
  text_draw(fb, 28, 1, "KM", rgb(90, 80, 120));
  // lap
  snprintf(s, sizeof(s), "%d/%d", g->lap, DUSTRUN_LAPS);
  text_draw(fb, 46, 1, s, rgb(0, 210, 190));
  if (prompt_waiting && (now / 300) % 2) {  // Claude needs you
    fb_rect(fb, 58, 0, 6, TOP, C_BAR);
    glyph_draw(fb, 59, 1, GLYPH_BANG, rgb(255, 60, 200));
  }
}

// A box of up to three lines, centred; a line starting with '>' leads with the confirm button instead.
static void box(fb_t* fb, int y, const char* const* lines, const rgb_t* colors, int n, const dustrun_labels_t* lb) {
  int w = 0;
  for (int i = 0; i < n; i++) {
    int lw = lines[i][0] == '>' ? text_width(lines[i] + 1) + 7 : text_width(lines[i]);
    if (lw > w) w = lw;
  }
  w += 6;
  int h = n * 7 + 3, x = (64 - w) / 2;
  fb_rect(fb, x, y, w, h, rgb(60, 34, 90));
  fb_rect(fb, x + 1, y + 1, w - 2, h - 2, rgb(0, 0, 0));
  for (int i = 0; i < n; i++) {
    int ty = y + 2 + i * 7;
    if (lines[i][0] == '>') {
      if (!lines[i][1]) continue;  // keep the room, draw nothing yet (restart guard)
      int lw = text_width(lines[i] + 1) + 7, lx = x + (w - lw) / 2;
      btn_draw(fb, lx, ty, lb->kind, lb->layout, BTN_CROSS, rgb(120, 170, 255));
      text_draw(fb, lx + 7, ty, lines[i] + 1, colors[i]);
    } else {
      text_draw(fb, x + (w - text_width(lines[i])) / 2, ty, lines[i], colors[i]);
    }
  }
}

static void draw_lights(const dustrun_t* g, fb_t* fb) {
  int lit = g->state == DUSTRUN_COUNTDOWN || g->paused_from == DUSTRUN_COUNTDOWN
                ? (3 * DUSTRUN_LIGHT_TICKS - g->countdown) / DUSTRUN_LIGHT_TICKS + 1
                : 4;  // 4 = green
  int x = 21, y = 8;
  fb_rect(fb, x, y, 22, 7, rgb(60, 34, 90));
  fb_rect(fb, x + 1, y + 1, 20, 5, rgb(0, 0, 0));
  for (int i = 0; i < 3; i++) {
    rgb_t c = lit == 4 ? rgb(60, 255, 110) : i < lit ? rgb(255, 40, 30) : rgb(50, 16, 16);
    fb_rect(fb, x + 3 + i * 6, y + 2, 4, 3, c);
  }
}

static __attribute__((noinline)) void draw_banner(const dustrun_t* g, fb_t* fb, const dustrun_labels_t* lb) {
  char l1[24];
  const char* lines[1] = {l1};
  rgb_t col[1] = {rgb(0, 230, 200)};
  if (g->banner == DUSTRUN_BAN_CHECK) {
    snprintf(l1, sizeof(l1), "CHECK +%d", DUSTRUN_CP_S);
  } else {
    char t[16];
    fmt_time(t, sizeof(t), g->banner_value);
    snprintf(l1, sizeof(l1), "%s %s", g->banner == DUSTRUN_BAN_FINAL ? "LAST" : "LAP", t);
    col[0] = g->banner == DUSTRUN_BAN_FINAL ? rgb(255, 200, 60) : rgb(230, 230, 240);
  }
  box(fb, 8, lines, col, 1, lb);
}

// The box over the road for the current state (its own frame: the render's stays small on the shell's stack).
static __attribute__((noinline)) void draw_overlay(const dustrun_t* g, fb_t* fb, uint32_t now, const dustrun_labels_t* lb) {
  char l1[24], l2[24], t[16];
  bool ready = (int32_t)(now - g->ended_at) >= DUSTRUN_GUARD_MS;
  const rgb_t amber = rgb(255, 170, 40), white = rgb(255, 255, 255), dim = rgb(170, 160, 190);
  const char* lines[3] = {l1, l2, ""};
  rgb_t col[3] = {white, dim, white};
  switch (g->state) {
    case DUSTRUN_TITLE:
      lines[0] = "DUSTRUN";
      col[0] = amber;
      lines[1] = ">RACE";
      col[1] = white;
      lines[2] = l1;
      col[2] = dim;
      if (g->best_race) {
        fmt_time(t, sizeof(t), g->best_race);
        snprintf(l1, sizeof(l1), "BEST %s", t);
      }
      box(fb, 9, lines, col, g->best_race ? 3 : 2, lb);
      break;
    case DUSTRUN_COUNTDOWN: draw_lights(g, fb); break;
    case DUSTRUN_RACING:
      if (g->race_ticks < 20) draw_lights(g, fb);
      else if (g->banner) draw_banner(g, fb, lb);
      break;
    case DUSTRUN_PAUSED:
      lines[0] = "PAUSED";
      snprintf(l2, sizeof(l2), "%s = GO", padmap_button_name(lb->kind, lb->layout, BTN_OPTIONS));
      box(fb, 11, lines, col, 2, lb);
      break;
    case DUSTRUN_FINISHED:
      fmt_time(t, sizeof(t), g->race_ticks);
      snprintf(l1, sizeof(l1), "FINISH %s", t);
      if (g->new_best) snprintf(l2, sizeof(l2), "SESSION BEST");
      else {
        fmt_time(t, sizeof(t), g->best_race);
        snprintf(l2, sizeof(l2), "BEST %s", t);
      }
      lines[2] = ready ? ">AGAIN" : ">";
      col[0] = rgb(120, 255, 140);
      col[1] = g->new_best ? amber : dim;
      box(fb, 9, lines, col, 3, lb);
      break;
    case DUSTRUN_TIMEUP:
      lines[0] = "TIME UP";
      col[0] = rgb(255, 80, 60);
      snprintf(l2, sizeof(l2), "LAP %d/%d", g->lap, DUSTRUN_LAPS);
      lines[2] = ready ? ">RETRY" : ">";
      box(fb, 9, lines, col, 3, lb);
      break;
  }
}

void dustrun_render(const dustrun_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, dustrun_labels_t labels) {
  draw_sky(g, fb, now);
  project(g);
  draw_road(g, fb);
  draw_things(g, fb, now);
  draw_me(g, fb, now);
  draw_bar(g, fb, now, prompt_waiting);
  draw_overlay(g, fb, now, &labels);
}
