#include "core/lander.h"

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "core/ui/btn.h"
#include "core/ui/text.h"

static const char* TAG = "lander";

// sin(k·15°) in Q8, k = 0..6 (cos(k) = SIN8[6 - k]).
static const int16_t SIN8[7] = {0, 66, 128, 181, 222, 247, 256};

// The ship in body coordinates (y down), centre of the body = (0,0). Rotated by the tilt when drawn / tested.
typedef struct {
  int8_t x, y;
  uint8_t part;  // 0 hull, 1 window, 2 leg, 3 beacon
} pt_t;
static const pt_t SHIP[] = {
    {0, -2, 3},                                         // beacon
    {-1, -1, 0}, {0, -1, 0}, {1, -1, 0},                // hull
    {-1, 0, 0},  {0, 0, 1},  {1, 0, 0},                 // hull + window
    {-1, 1, 0},  {0, 1, 0},  {1, 1, 0},                 //
    {-2, 2, 2},  {2, 2, 2},                             // feet
};
#define SHIP_N ((int)(sizeof(SHIP) / sizeof(SHIP[0])))

static uint32_t rnd_state(uint32_t* s) {  // xorshift32: deterministic per seed, no libc rand
  uint32_t x = *s ? *s : 0x9e3779b9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return *s = x;
}

static int sin8(int a) { return a >= 0 ? SIN8[a] : -SIN8[-a]; }
static int cos8(int a) { return SIN8[6 - (a >= 0 ? a : -a)]; }
static int round8(int v) { return v >= 0 ? (v + 128) >> 8 : -((-v + 128) >> 8); }
static int px_of(int32_t q) { return (int)((q + LANDER_ONE / 2) >> 16); }  // Q16 → nearest pixel (q ≥ 0 here)
static int wrapx(int x) { return ((x % LANDER_W) + LANDER_W) % LANDER_W; }

// A ship point rotated by `a` steps (clockwise on screen: + leans right).
static void rot(int a, int lx, int ly, int* ox, int* oy) {
  int s = sin8(a), c = cos8(a);
  *ox = round8(lx * c - ly * s);
  *oy = round8(lx * s + ly * c);
}

int lander_speed_px_s(int32_t v) { return (int)(v / 1638); }

int lander_pad_mult(int w) { return w >= 10 ? 1 : w >= 8 ? 2 : w >= 6 ? 3 : 4; }

int lander_pad_at(const lander_t* g, int cx) {
  for (int i = 0; i < g->n_pads; i++) {
    const lander_pad_t* p = &g->pads[i];
    if (cx - 2 >= p->x0 && cx + 2 <= p->x0 + p->w - 1) return i;
  }
  return -1;
}

// ---------------------------------------------------------------- levels

static void level_pads(int level, int* wide, int* narrow) {
  static const uint8_t W[][2] = {{11, 7}, {9, 6}, {8, 6}, {7, 5}, {6, 5}};
  int i = level - 1 < 4 ? level - 1 : 4;
  *wide = W[i][0];
  *narrow = W[i][1];
}

static int level_fuel(int level) {
  int f = 400 - 40 * (level - 1);
  return f < 160 ? 160 : f;
}

// Builds level g->level from g->level_seed: same seed → same moon (a retry after a crash replays it).
static void build_level(lander_t* g) {
  uint32_t r = g->level_seed ? g->level_seed : 1;
  int wide, narrow;
  level_pads(g->level, &wide, &narrow);
  bool narrow_left = rnd_state(&r) & 1;
  int w0 = narrow_left ? narrow : wide, w1 = narrow_left ? wide : narrow;
  g->n_pads = 2;
  g->pads[0] = (lander_pad_t){.x0 = (uint8_t)(2 + rnd_state(&r) % (uint32_t)(27 - w0)), .w = (uint8_t)w0,
                              .y = (uint8_t)(20 + rnd_state(&r) % 6), .mult = (uint8_t)lander_pad_mult(w0)};
  g->pads[1] = (lander_pad_t){.x0 = (uint8_t)(34 + rnd_state(&r) % (uint32_t)(29 - w1)), .w = (uint8_t)w1,
                              .y = (uint8_t)(20 + rnd_state(&r) % 6), .mult = (uint8_t)lander_pad_mult(w1)};
  // rugged ridge: a random walk with the odd cliff, flattened on the pads
  int h = 17 + (int)(rnd_state(&r) % 10);
  for (int x = 0; x < LANDER_W; x++) {
    int on = -1;
    for (int i = 0; i < g->n_pads; i++)
      if (x >= g->pads[i].x0 && x < g->pads[i].x0 + g->pads[i].w) on = i;
    if (on >= 0) {
      h = g->pads[on].y;
    } else {
      uint32_t k = rnd_state(&r);
      h += (int)(k % 5) - 2;
      if (k % 9 == 0) h += (k & 0x100) ? 3 : -3;  // a cliff
      // the column next to a pad stands proud of it, so pads read as ledges
      for (int i = 0; i < g->n_pads; i++)
        if (x == g->pads[i].x0 - 1 || x == g->pads[i].x0 + g->pads[i].w)
          if (h >= g->pads[i].y) h = g->pads[i].y - 1;
      h = h < 14 ? 14 : h > 30 ? 30 : h;
    }
    g->ground[x] = (uint8_t)h;
  }
  for (int i = 0; i < LANDER_STARS; i++) {
    int x = (int)(rnd_state(&r) % LANDER_W);
    int room = g->ground[x] - LANDER_FIELD_Y - 2;
    g->star_x[i] = (uint8_t)x;
    g->star_y[i] = (uint8_t)(LANDER_FIELD_Y + (room > 0 ? (int)(rnd_state(&r) % (uint32_t)room) : 0));
  }
  // the ship starts high, drifting sideways
  g->x = (int32_t)(6 + rnd_state(&r) % 52) * LANDER_ONE;
  g->y = (LANDER_FIELD_Y + 2) * LANDER_ONE;
  int32_t drift = (int32_t)(2 * 1638 + rnd_state(&r) % (2 * 1638));
  g->vx = (rnd_state(&r) & 1) ? drift : -drift;
  g->vy = 0;
  g->angle = 0;
  g->wind = 0;
  if (g->level >= 3) {
    int32_t w = 16 * (g->level - 2);
    if (w > 48) w = 48;
    g->wind = (rnd_state(&r) & 1) ? w : -w;
  }
  g->fuel = g->fuel_max = (int16_t)level_fuel(g->level);
  g->landed_pad = -1;
  g->thrusting = false;
  g->thrust_until = 0;
  g->thrust_seen = false;
  g->rot_dir = 0;
  g->empty_logged = false;
  g->steps = 0;
  g->state = LANDER_READY;
  LOG_I(TAG, "level %d: pads %d@%d (x%d) %d@%d (x%d), fuel %d, wind %d, ships %d", g->level, g->pads[0].w,
        g->pads[0].x0, g->pads[0].mult, g->pads[1].w, g->pads[1].x0, g->pads[1].mult, g->fuel, (int)g->wind, g->ships);
}

void lander_reset(lander_t* g, uint32_t seed) {
  int best = g->best;
  memset(g, 0, sizeof(*g));
  g->best = best;
  g->rng = seed ? seed : 1;  // xorshift: any non-zero state
  g->level = 1;
  g->ships = LANDER_SHIPS;
  g->level_seed = rnd_state(&g->rng);
  build_level(g);
  LOG_I(TAG, "new game (seed 0x%08x, best %d)", (unsigned)seed, g->best);
}

// ---------------------------------------------------------------- input

static void rotate(lander_t* g, int dir) {
  int a = g->angle + dir;
  if (a > LANDER_ANGLE_MAX) a = LANDER_ANGLE_MAX;
  if (a < -LANDER_ANGLE_MAX) a = -LANDER_ANGLE_MAX;
  g->angle = (int8_t)a;
}

static bool ended(const lander_t* g) { return g->state == LANDER_LANDED || g->state == LANDER_CRASHED; }

bool lander_press(lander_t* g, button_t b, uint32_t now) {
  if (b == BTN_OPTIONS) {
    if (g->state == LANDER_PLAYING) {
      g->state = LANDER_PAUSED;
      g->thrusting = false;
      LOG_I(TAG, "paused (level %d, score %d)", g->level, g->score);
    } else if (g->state == LANDER_PAUSED) {
      g->state = LANDER_PLAYING;
      g->sim_t = now;  // no catch-up for the time spent paused
      g->thrust_until = 0;
      LOG_I(TAG, "resumed");
    }
    return true;
  }
  bool thrust = b == BTN_CROSS || b == BTN_UP;
  if (thrust && ended(g)) {
    if ((int32_t)(now - g->ended_at) < LANDER_GUARD_MS) return true;  // don't skip the result by mashing
    if (g->state == LANDER_LANDED) {
      g->level++;
      g->level_seed = rnd_state(&g->rng);
      LOG_I(TAG, "next level %d (score %d)", g->level, g->score);
      build_level(g);
    } else if (g->ships > 0) {
      LOG_I(TAG, "retry level %d (%d ships left)", g->level, g->ships);
      build_level(g);  // same seed: the same moon again
    } else {
      lander_reset(g, g->rng ^ now);
    }
    return true;
  }
  if (g->state == LANDER_PAUSED) return false;
  if (thrust) {
    if (g->state == LANDER_READY) {
      g->state = LANDER_PLAYING;
      g->sim_t = now;
      LOG_I(TAG, "launch (level %d)", g->level);
    }
    g->thrust_until = now + LANDER_PULSE_MS;
    g->thrust_seen = false;
    return true;
  }
  if ((b == BTN_LEFT || b == BTN_RIGHT) && g->state == LANDER_PLAYING) {
    int dir = b == BTN_LEFT ? -1 : 1;
    rotate(g, dir);
    g->rot_dir = (int8_t)dir;
    g->rot_next = now + LANDER_ROT_DELAY_MS;
    return true;
  }
  return false;
}

void lander_set_held(lander_t* g, uint32_t held, int stick_x, uint32_t now) {
  g->held = held;
  g->stick = (int8_t)(stick_x < 0 ? -1 : stick_x > 0 ? 1 : 0);
  if (held & (BTN_CROSS | BTN_UP)) g->thrust_seen = true;
  else if (g->thrust_seen) {  // the real button came up: stop the press pulse at once
    g->thrust_seen = false;
    g->thrust_until = 0;
  }
  int pad_dir = (held & BTN_LEFT) ? -1 : (held & BTN_RIGHT) ? 1 : 0;
  int dir = pad_dir ? pad_dir : stick_x < 0 ? -1 : stick_x > 0 ? 1 : 0;
  if (dir != g->rot_dir) {
    // the d-pad's own press event rotates; the stick has no press event, so its first push rotates here
    if (dir && !pad_dir && g->state == LANDER_PLAYING) rotate(g, dir);
    g->rot_dir = (int8_t)dir;
    g->rot_next = now + LANDER_ROT_DELAY_MS;
  }
}

// ---------------------------------------------------------------- physics

// Does the ship touch rock? (any point at or below its column's surface)
static bool touching(const lander_t* g) {
  int cx = px_of(g->x), cy = (int)(g->y >> 16);
  for (int i = 0; i < SHIP_N; i++) {
    int ox, oy;
    rot(g->angle, SHIP[i].x, SHIP[i].y, &ox, &oy);
    if (cy + oy >= g->ground[wrapx(cx + ox)]) return true;
  }
  return false;
}

static int touchdown(lander_t* g, uint32_t t) {
  int cx = wrapx(px_of(g->x));
  int pad = lander_pad_at(g, cx);
  int vy = lander_speed_px_s(g->vy), vx = lander_speed_px_s(g->vx);
  const char* why = pad < 0 ? "missed the pads"
                    : g->vy > LANDER_SAFE_VY ? "too fast down"
                    : (g->vx > LANDER_SAFE_VX || g->vx < -LANDER_SAFE_VX) ? "too fast sideways"
                    : (g->angle > LANDER_SAFE_ANGLE || g->angle < -LANDER_SAFE_ANGLE) ? "tilted"
                                                                                       : NULL;
  g->ended_at = t;
  g->thrusting = false;
  if (!why) {
    const lander_pad_t* p = &g->pads[pad];
    g->x = (int32_t)cx * LANDER_ONE;
    g->y = (int32_t)(p->y - 3) * LANDER_ONE;  // feet on the pad
    g->vx = g->vy = 0;
    g->angle = 0;
    g->landed_pad = pad;
    g->last_points = 50 * p->mult + 100 * g->fuel / (g->fuel_max ? g->fuel_max : 1);
    g->score += g->last_points;
    if (g->score > g->best) g->best = g->score;
    g->state = LANDER_LANDED;
    LOG_I(TAG, "landed on pad %d (x%d) at %d,%d px/s tilt %d: +%d, score %d, fuel left %d", pad, p->mult, vx, vy,
          g->angle, g->last_points, g->score, g->fuel);
    return LANDER_EV_LANDED;
  }
  g->crash_x = (int16_t)cx;
  g->crash_y = (int16_t)(g->y >> 16);
  g->ships--;
  g->last_points = 0;
  g->state = LANDER_CRASHED;
  if (g->ships <= 0 && g->score > g->best) g->best = g->score;
  LOG_I(TAG, "crashed (%s: %d,%d px/s, tilt %d, x %d) on level %d: %d ships left, score %d", why, vx, vy, g->angle,
        cx, g->level, g->ships, g->score);
  if (g->ships <= 0) LOG_I(TAG, "game over: score %d, best %d", g->score, g->best);
  return LANDER_EV_CRASHED;
}

static int step(lander_t* g, uint32_t t) {
  int ev = 0;
  bool want = (g->held & (BTN_CROSS | BTN_UP)) || (int32_t)(t - g->thrust_until) < 0;
  bool burn = want && g->fuel > 0;
  if (want && !g->fuel && !g->empty_logged) {
    g->empty_logged = true;
    LOG_I(TAG, "out of fuel (level %d)", g->level);
    ev |= LANDER_EV_EMPTY;
  }
  if (burn && !g->thrusting) ev |= LANDER_EV_THRUST;
  g->thrusting = burn;
  g->vy += LANDER_GRAVITY;
  g->vx += g->wind;
  if (burn) {
    g->fuel--;
    g->vx += (LANDER_THRUST * sin8(g->angle)) / 256;
    g->vy -= (LANDER_THRUST * cos8(g->angle)) / 256;
  }
  g->x += g->vx;
  g->y += g->vy;
  g->x = ((g->x % (LANDER_W * LANDER_ONE)) + LANDER_W * LANDER_ONE) % (LANDER_W * LANDER_ONE);  // wraps around
  int32_t top = (LANDER_FIELD_Y + 2) * LANDER_ONE;  // the beacon stays on screen
  if (g->y < top) {
    g->y = top;
    if (g->vy < 0) g->vy = 0;
  }
  g->steps++;
  if (touching(g)) ev |= touchdown(g, t);
  return ev;
}

int lander_tick(lander_t* g, uint32_t now) {
  if (g->state != LANDER_PLAYING) return 0;
  int ev = 0;
  // holding ←/→ (or the stick, as lander_set_held last saw them) repeats the rotation
  bool held_dir = g->rot_dir < 0 ? ((g->held & BTN_LEFT) || g->stick < 0) : ((g->held & BTN_RIGHT) || g->stick > 0);
  if (g->rot_dir && held_dir && (int32_t)(now - g->rot_next) >= 0) {
    rotate(g, g->rot_dir);
    g->rot_next = now + LANDER_ROT_REPEAT_MS;
  }
  for (int n = 0; n < 8 && (int32_t)(now - g->sim_t) >= 0 && g->state == LANDER_PLAYING; n++) {
    ev |= step(g, g->sim_t);
    g->sim_t += LANDER_TICK_MS;
  }
  if ((int32_t)(now - g->sim_t) >= 0) g->sim_t = now + LANDER_TICK_MS;  // far behind (stall): don't fast-forward
  return ev;
}

// ---------------------------------------------------------------- render

static const rgb_t C_BAR = {16, 16, 40}, C_RULE = {40, 40, 90};

static void arrow(fb_t* fb, int x, int y, bool down, rgb_t c) {  // 5x5, pointing down (or up)
  static const char* const D[5] = {"..#..", "..#..", "#.#.#", ".###.", "..#.."};
  for (int r = 0; r < 5; r++)
    for (int k = 0; k < 5; k++)
      if (D[down ? r : 4 - r][k] == '#') fb_px(fb, x + k, y + r, c);
}

static void draw_bar(const lander_t* g, fb_t* fb, uint32_t now, bool prompt_waiting) {
  char s[16];
  fb_rect(fb, 0, 0, 64, 7, C_BAR);
  fb_rect(fb, 0, 7, 64, 1, C_RULE);
  snprintf(s, sizeof(s), "%d", g->score);
  text_draw(fb, 1, 1, s, rgb(255, 225, 140));
  // fuel gauge
  int pct = g->fuel_max ? 100 * g->fuel / g->fuel_max : 0;
  rgb_t fc = pct >= 25 ? rgb(255, 170, 40) : (pct >= 10 || (now / 250) % 2) ? rgb(255, 60, 40) : rgb(90, 20, 10);
  text_draw(fb, 20, 1, "F", rgb(110, 100, 80));
  fb_rect(fb, 24, 2, 16, 3, rgb(50, 36, 14));
  fb_rect(fb, 24, 2, (16 * g->fuel + g->fuel_max - 1) / (g->fuel_max ? g->fuel_max : 1), 3, fc);
  // speed: down/up arrow + px/s, green when slow enough to land; then drift < > when it matters
  int vy = lander_speed_px_s(g->vy), vx = lander_speed_px_s(g->vx);
  rgb_t ok = rgb(100, 255, 120), bad = rgb(255, 70, 60);
  arrow(fb, 41, 1, g->vy >= 0, g->vy <= LANDER_SAFE_VY ? ok : bad);
  snprintf(s, sizeof(s), "%d", vy < 0 ? -vy : vy > 99 ? 99 : vy);
  text_draw(fb, 47, 1, s, g->vy <= LANDER_SAFE_VY ? ok : bad);
  if (vx) text_draw(fb, 56, 1, vx < 0 ? "<" : ">", g->vx <= LANDER_SAFE_VX && g->vx >= -LANDER_SAFE_VX ? ok : bad);
  if (prompt_waiting && (now / 300) % 2) {  // Claude needs you
    fb_rect(fb, 58, 0, 6, 7, C_BAR);
    glyph_draw(fb, 59, 1, GLYPH_BANG, rgb(255, 60, 200));
  }
}

static void draw_world(const lander_t* g, fb_t* fb, uint32_t now) {
  for (int i = 0; i < LANDER_STARS; i++) {
    int tw = (int)((now / 400 + (uint32_t)i * 7) % 11);  // a gentle twinkle
    uint8_t v = (uint8_t)(i % 3 == 0 ? 150 : 70);
    if (tw == 0) v = (uint8_t)(v / 3);
    fb_px(fb, g->star_x[i], g->star_y[i], rgb(v, v, (uint8_t)(v + 20 > 255 ? 255 : v + 20)));
  }
  for (int x = 0; x < LANDER_W; x++) {
    int top = g->ground[x];
    fb_px(fb, x, top, rgb(150, 138, 128));
    for (int y = top + 1; y < 32; y++) {
      int d = y - top, k = 70 - d * 5;
      if (k < 26) k = 26;
      if (((x * 7 + y * 13) % 11) == 0) k += 14;  // speckle
      fb_px(fb, x, y, rgb((uint8_t)k, (uint8_t)(k * 9 / 10), (uint8_t)(k * 8 / 10)));
    }
  }
  for (int i = 0; i < g->n_pads; i++) {
    const lander_pad_t* p = &g->pads[i];
    bool lit = g->landed_pad == i || (now / 500 + (uint32_t)i) % 2;
    fb_rect(fb, p->x0, p->y, p->w, 1, rgb(80, 220, 255));
    fb_px(fb, p->x0, p->y, lit ? rgb(120, 255, 140) : rgb(30, 90, 50));  // edge lights
    fb_px(fb, p->x0 + p->w - 1, p->y, lit ? rgb(120, 255, 140) : rgb(30, 90, 50));
    char m[4];
    snprintf(m, sizeof(m), "%d", p->mult);
    if (p->y + 7 <= 32) text_draw(fb, p->x0 + (p->w - 3) / 2, p->y + 2, m, rgb(60, 150, 190));
  }
}

static void draw_ship(const lander_t* g, fb_t* fb, uint32_t now) {
  int cx = px_of(g->x), cy = (int)(g->y >> 16);
  if (g->thrusting && g->state == LANDER_PLAYING) {  // flame out of the bottom, flickering
    int len = 1 + (int)((now / 60) % 2);
    for (int k = 2; k <= 2 + len; k++) {
      int ox, oy;
      rot(g->angle, 0, k, &ox, &oy);
      fb_px(fb, wrapx(cx + ox), cy + oy, k == 2 ? rgb(255, 240, 150) : rgb(255, 120, 30));
    }
  }
  for (int i = 0; i < SHIP_N; i++) {
    int ox, oy;
    rot(g->angle, SHIP[i].x, SHIP[i].y, &ox, &oy);
    rgb_t c = SHIP[i].part == 1   ? rgb(80, 200, 255)
              : SHIP[i].part == 2 ? rgb(220, 170, 60)
              : SHIP[i].part == 3 ? ((now / 400) % 2 ? rgb(255, 60, 60) : rgb(110, 20, 20))
                                  : rgb(205, 205, 215);
    fb_px(fb, wrapx(cx + ox), cy + oy, c);
  }
}

static void draw_explosion(const lander_t* g, fb_t* fb, uint32_t now) {
  static const int8_t DIR[10][2] = {{-9, -14}, {8, -15}, {-14, -6}, {14, -7}, {-4, -18},
                                    {5, -11},  {-11, -2}, {12, -2},  {0, -9},   {-6, -8}};
  int age = (int)(now - g->ended_at);
  for (int i = 0; i < 3; i++)  // the wreck stays
    fb_px(fb, g->crash_x - 1 + i, g->crash_y + 1 - (i == 1), rgb(110, 40, 30));
  if (age < 0 || age > 1400) return;
  rgb_t c = age < 150 ? rgb(255, 255, 220) : age < 450 ? rgb(255, 200, 60) : age < 900 ? rgb(255, 100, 30)
                                                                                      : rgb(140, 30, 20);
  for (int i = 0; i < 10; i++) {
    int t = age;  // ms
    int x = g->crash_x + DIR[i][0] * t / 1000;
    int y = g->crash_y + DIR[i][1] * t / 1000 + 9 * t / 1000 * t / 1000;  // falls back a little
    if (y < LANDER_FIELD_Y) continue;
    if (x >= 0 && x < 64 && y < 32 && y >= g->ground[x]) continue;  // sparks don't go into the rock
    fb_px(fb, x, y, c);
  }
  if (age < 200) fb_rect(fb, g->crash_x - 1, g->crash_y - 1, 3, 3, rgb(255, 255, 255));  // the flash
}

// A box with one or two lines; line 2 leads with the confirm button (l2 "" = keep the room, draw nothing yet).
// side 0 = centred on the field; -1 / +1 = against the left / right edge, top of the field (away from the ship).
// pips > 0: that many little ships after line 2 (ships left).
static void box(fb_t* fb, int side, const char* l1, rgb_t c1, const lander_labels_t* lb, const char* l2, int pips) {
  int w1 = text_width(l1), w2 = l2 ? text_width(l2) + 7 + pips * 4 + (pips ? 2 : 0) : 0;
  int w = (w1 > w2 ? w1 : w2) + 6, h = l2 ? 16 : 9;
  int x = side < 0 ? 1 : side > 0 ? 63 - w : (64 - w) / 2, y = side ? 9 : l2 ? 13 : 17;
  fb_rect(fb, x, y, w, h, C_RULE);
  fb_rect(fb, x + 1, y + 1, w - 2, h - 2, rgb(0, 0, 0));
  text_draw(fb, x + (w - w1) / 2, y + 2, l1, c1);
  if (l2 && l2[0]) {
    int x2 = x + (w - w2) / 2;
    btn_draw(fb, x2, y + 9, lb->kind, lb->layout, BTN_CROSS, rgb(120, 170, 255));
    int xe = text_draw(fb, x2 + 7, y + 9, l2, rgb(255, 255, 255)) + 2;
    for (int i = 0; i < pips; i++) {  // a tiny ship: .#. / ### / #.#
      int px = xe + i * 4;
      fb_px(fb, px + 1, y + 10, rgb(205, 205, 215));
      fb_rect(fb, px, y + 11, 3, 1, rgb(205, 205, 215));
      fb_px(fb, px, y + 12, rgb(220, 170, 60));
      fb_px(fb, px + 2, y + 12, rgb(220, 170, 60));
    }
  }
}

void lander_render(const lander_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, lander_labels_t labels) {
  char l1[24];
  draw_world(g, fb, now);
  if (g->state == LANDER_CRASHED) draw_explosion(g, fb, now);
  else draw_ship(g, fb, now);
  draw_bar(g, fb, now, prompt_waiting);
  bool ready = (int32_t)(now - g->ended_at) >= LANDER_GUARD_MS;
  int away = (g->state == LANDER_CRASHED ? g->crash_x : px_of(g->x)) < 32 ? 1 : -1;  // the side without the ship
  switch (g->state) {
    case LANDER_READY:
      snprintf(l1, sizeof(l1), "LEVEL %d", g->level);
      box(fb, 0, l1, rgb(255, 225, 140), &labels, "GO", g->ships);
      break;
    case LANDER_PAUSED: box(fb, 0, "PAUSED", rgb(255, 255, 255), &labels, NULL, 0); break;
    case LANDER_LANDED:
      snprintf(l1, sizeof(l1), "+%d", g->last_points);
      box(fb, away, l1, rgb(120, 255, 140), &labels, ready ? "NEXT" : "", 0);
      break;
    case LANDER_CRASHED:
      if (!ready) break;  // let the explosion play
      if (g->ships > 0) box(fb, away, "CRASH", rgb(255, 80, 60), &labels, "RETRY", 0);
      else box(fb, 0, "GAME OVER", rgb(255, 80, 60), &labels, "AGAIN", 0);
      break;
    default: break;
  }
}
