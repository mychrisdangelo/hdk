// DIGDASH — design
//
// Hook: a side-scrolling cave run with a miner and a big shovel. Jump, point the shovel down, and POGO: every slime,
//       bat, dirt mound and crate you land on bounces you straight back up and pops coins out. Keep bouncing
//       without touching the ground and the chain grows: coins are worth ×2, ×3 … ×5.
//
// Feel (the point of the game): a normal 2D platformer, not an auto-runner. You walk; the camera follows you
//   forward (never back) and stops when you stop. Arcs are quick and snappy (a full jump is ~0.5 s, no floaty
//   apex); hold ✕ for a full jump, let go early for a hop. A pogo bounce is fast, with a squash, a dust puff, a
//   50 ms hit-stop and a thump of rumble; hold ✕ as you land it to bounce higher. The shovel's hitbox is generous
//   (the whole blade, "from above" within 2 rows): near misses count. Coyote time and a jump buffer forgive timing.
//
// Controls (roles, so every controller works the same; the screen draws the controller's own buttons):
//   ←/→ or the stick = walk; the bottom face button (✕ on PlayStation, B on Switch) = jump (hold for height) — the
//   app maps buttons by position, so the game sees jump as BTN_CROSS; ↓ in the air = shovel down (it stays down,
//   bounce after bounce, until you land; ↑ lifts it); the left face button (□ on PlayStation, Y on Switch; ○ / A
//   too) = SHOVEL SWIPE (the way you face): knocks seeds back (they
//   then hit enemies), breaks crates, kills slimes and bats, flips a beetle onto its back (then a pogo finishes it
//   for 5 coins); OPTIONS = pause; only PS / Home leaves (the run pauses).
//   Keyboard / API presses carry no release: ←/→ walk DIGDASH_PULSE_MS; a ✕ press is a full jump.
//
// The world: stitched from chunks (flat, mounds, slimes, bats, beetle, spitter, steps, pits, and from level 2 a
//   pit too wide to jump that you cross by bouncing off the bats hovering over it). The first four are gentle.
//   Touch an enemy with your body or a seed = lose a heart (3); fall in a pit = lose a heart. Mounds and crates
//   never hurt. A step up of more than 2 px is a wall: jump it.
//   SLIME green blob, patrols                     pogo 2 coins
//   BAT   pink, waves up and down (hovers over pits) pogo 2 coins
//   BEETLE steel shell: a pogo just bounces off   the swipe flips it → pogo 5 coins
//   SPITTER orange bulb, spits seeds at you        pogo 3; or swipe the seed back into it
//   MOUND dirt pile with a glint, two digs         pogo 3 coins each
//   CRATE wooden                                   pogo or swipe 4 coins
// Score = gold (coins collected × their chain value). Best kept for the session.
//
// Physics: fixed 25 ms steps (40 Hz), integer Q8 maths, xorshift32: same seed + same inputs = same run. The ground is
// a 128-column ring generated just ahead of the camera; everything else lives in fixed pools.
#include "core/digdash.h"

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "core/ui/btn.h"
#include "core/ui/text.h"

static const char* TAG = "digdash";

#define Q 256
#define RING_MASK (DIGDASH_RING - 1)
#define GROUND_MIN 24  // highest ground row
#define GROUND_MAX 29  // lowest
#define GROUND_START 28
#define LOOKAHEAD 96   // columns generated past the screen's left edge (+ the longest chunk ≤ 28 < the ring)
#define PIT_DEATH_Y 34
#define FREEZE_TICKS 2
#define KNOCK_TICKS 8
#define COIN_POP_TICKS 6  // a coin can't be caught until it has visibly popped out
#define COIN_LIFE 320

static uint32_t rnd(uint32_t* s) {  // xorshift32
  uint32_t x = *s ? *s : 0x9e3779b9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return *s = x;
}
static int rnd_range(uint32_t* s, int lo, int hi) { return lo + (int)(rnd(s) % (uint32_t)(hi - lo + 1)); }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int iabs(int v) { return v < 0 ? -v : v; }
static int sin64(uint32_t a) {  // a: 0..255 = one turn → -64..64
  static const int8_t T[17] = {0, 6, 12, 19, 24, 30, 36, 41, 45, 49, 53, 56, 59, 61, 63, 64, 64};
  a &= 255;
  int q = (int)(a & 63);
  if (a < 64) return T[q * 16 / 64];
  if (a < 128) return T[16 - q * 16 / 64];
  if (a < 192) return -T[q * 16 / 64];
  return -T[16 - q * 16 / 64];
}
static bool overlap(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
  return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

static const char* const KIND_NAMES[] = {"none", "slime", "bat", "beetle", "spitter", "mound", "crate"};
const char* digdash_kind_name(int kind) { return kind >= 0 && kind <= THING_CRATE ? KIND_NAMES[kind] : "?"; }

static void thing_size(const digdash_thing_t* t, int* w, int* h) {
  switch (t->kind) {
    case THING_SLIME: *w = 5, *h = 3; return;
    case THING_BAT: *w = 5, *h = 3; return;
    case THING_BEETLE: *w = 6, *h = 4; return;
    case THING_SPITTER: *w = 4, *h = 6; return;
    case THING_MOUND: *w = 7, *h = t->hp > 1 ? 4 : 3; return;
    case THING_CRATE: *w = 5, *h = 5; return;
    default: *w = 0, *h = 0; return;
  }
}

// ---------------------------------------------------------------- the ground

static int level(uint32_t col) { return clampi((int)(col / DIGDASH_LEVEL_COLS), 0, 6); }
static int floor_col(const digdash_t* g, int32_t col) { return g->floor_[(uint32_t)col & RING_MASK]; }
static uint32_t scroll_col(const digdash_t* g) { return g->scroll_q >> 8; }
static int to_screen(const digdash_t* g, int32_t wx_q) { return (int)((int32_t)(wx_q - (int32_t)g->scroll_q) >> 8); }

int digdash_floor_at(const digdash_t* g, int screen_x) { return floor_col(g, (int32_t)scroll_col(g) + screen_x); }
void digdash_set_floor(digdash_t* g, int screen_x, int row) {
  g->floor_[(scroll_col(g) + (uint32_t)screen_x) & RING_MASK] = (uint8_t)row;
}

static int spawn_at(digdash_t* g, digdash_kind_t kind, int32_t wcol, int row) {
  for (int i = 0; i < DIGDASH_THINGS; i++) {
    digdash_thing_t* t = &g->things[i];
    if (t->kind) continue;
    memset(t, 0, sizeof(*t));
    t->kind = (uint8_t)kind;
    t->hp = kind == THING_MOUND ? 2 : 1;
    int w, h;
    thing_size(t, &w, &h);
    if (row <= 0) {  // on the ground under its middle
      int f = floor_col(g, wcol + w / 2);
      row = (f ? f : GROUND_MAX) - h;
    }
    t->x = wcol * Q;
    t->y = row * Q;
    t->base_y = (int16_t)row;
    t->t = (uint16_t)rnd_range(&g->rng, 0, 60);  // desync animations / spitter timers
    if (kind == THING_SLIME) t->vx = -40;
    else if (kind == THING_BEETLE) t->vx = -32;
    else if (kind == THING_BAT) t->vx = -24;
    LOG_D(TAG, "spawn %s at column %d row %d", digdash_kind_name(kind), (int)wcol, row);
    return i;
  }
  return -1;
}

static void put(digdash_t* g, int row) { g->floor_[g->gen_col++ & RING_MASK] = (uint8_t)row; }
static void flat(digdash_t* g, int n) {
  for (int i = 0; i < n; i++) put(g, g->ground);
}

typedef enum { CH_FLAT, CH_MOUNDS, CH_SLIMES, CH_BATS, CH_BEETLE, CH_SPITTER, CH_STEP, CH_PIT, CH_BRIDGE, CH_N } chunk_t;

static void gen_chunk(digdash_t* g) {
  int32_t c = (int32_t)g->gen_col;
  int d = level(g->gen_col);
  chunk_t k;
  static const chunk_t INTRO[] = {CH_FLAT, CH_MOUNDS, CH_SLIMES, CH_FLAT};
  if (g->chunks < 4) {
    k = INTRO[g->chunks];
  } else {  // weighted pick; the mean ones only from their level
    static const uint8_t W[CH_N] = {2, 3, 3, 3, 2, 2, 3, 3, 2};
    static const uint8_t FROM[CH_N] = {0, 0, 0, 0, 0, 1, 0, 0, 2};
    int total = 0;
    for (int i = 0; i < CH_N; i++) total += d >= FROM[i] ? W[i] : 0;
    int r = rnd_range(&g->rng, 0, total - 1);
    k = CH_FLAT;
    for (int i = 0; i < CH_N; i++) {
      if (d < FROM[i]) continue;
      if (r < W[i]) {
        k = (chunk_t)i;
        break;
      }
      r -= W[i];
    }
  }
  int bat_row = g->ground - 14;  // waving ±2 its lowest row still clears your head; a full jump lands on it
  switch (k) {
    case CH_FLAT:
      if (g->chunks == 0) {
        flat(g, 28);
        break;
      }
      flat(g, rnd_range(&g->rng, 14, 22));
      if (g->chunks == 3 || rnd(&g->rng) % 5 < 2) spawn_at(g, THING_CRATE, c + 7, 0);
      break;
    case CH_MOUNDS:
      flat(g, 24);
      spawn_at(g, THING_MOUND, c + 4, 0);
      spawn_at(g, THING_MOUND, c + 15, 0);
      break;
    case CH_SLIMES:
      flat(g, 22);
      spawn_at(g, THING_SLIME, c + 8, 0);
      if (d >= 2 || rnd(&g->rng) % 3 == 0) spawn_at(g, THING_SLIME, c + 16, 0);
      break;
    case CH_BATS:
      flat(g, 22);
      spawn_at(g, THING_BAT, c + 8, bat_row + rnd_range(&g->rng, -1, 0));
      if (d >= 1 && rnd(&g->rng) % 2) spawn_at(g, THING_BAT, c + 17, bat_row - 1);
      break;
    case CH_BEETLE:
      flat(g, 20);
      spawn_at(g, THING_BEETLE, c + 10, 0);
      break;
    case CH_SPITTER:
      flat(g, 20);
      spawn_at(g, THING_SPITTER, c + 13, 0);
      break;
    case CH_STEP: {
      int dh = rnd_range(&g->rng, 2, 5) * (rnd(&g->rng) % 2 ? 1 : -1);
      int to = clampi(g->ground + dh, GROUND_MIN, GROUND_MAX);
      if (to == g->ground) to = clampi(g->ground - dh, GROUND_MIN, GROUND_MAX);
      g->ground = (uint8_t)to;
      flat(g, rnd_range(&g->rng, 12, 16));
      break;
    }
    case CH_PIT: {
      flat(g, 5);
      int w = 4 + (d < 4 ? d : 4) + rnd_range(&g->rng, 0, 1);  // ≤ 9: a full jump clears it
      if (d >= 1 && rnd(&g->rng) % 2) {
        int i = spawn_at(g, THING_BAT, (int32_t)g->gen_col + w / 2 - 2, bat_row);
        if (i >= 0) g->things[i].vx = 0;  // a stepping stone: it hovers over the pit
      }
      for (int i = 0; i < w; i++) put(g, 0);
      flat(g, 5);
      break;
    }
    case CH_BRIDGE: {  // too wide to jump: bounce off the bats
      flat(g, 4);
      int w = rnd_range(&g->rng, 16, 20);
      int32_t p = (int32_t)g->gen_col;
      for (int n = 1; n <= 2; n++) {
        int i = spawn_at(g, THING_BAT, p + w * n / 3 - 2, bat_row + 2);  // lower: nobody stands under these
        if (i >= 0) g->things[i].vx = 0;
      }
      for (int i = 0; i < w; i++) put(g, 0);
      flat(g, 4);
      break;
    }
    default: flat(g, 8); break;
  }
  g->chunks = (uint8_t)(g->chunks < 255 ? g->chunks + 1 : 255);
}

static void fill(digdash_t* g) {
  while (g->gen_col < scroll_col(g) + LOOKAHEAD) gen_chunk(g);
}
void digdash_fill(digdash_t* g) { fill(g); }

// ---------------------------------------------------------------- pools

static void puff(digdash_t* g, int wx, int y, rgb_t c) {
  for (int i = 0; i < DIGDASH_PUFFS; i++)
    if (!g->puffs[i].age) {
      g->puffs[i] = (digdash_puff_t){.x = (int16_t)wx, .y = (int16_t)y, .age = 1, .c = c};
      return;
    }
}

static void drop_coins(digdash_t* g, int32_t x, int32_t y, int n) {
  int value = clampi(g->chain, 1, DIGDASH_CHAIN_MAX);
  for (int k = 0; k < n; k++)
    for (int i = 0; i < DIGDASH_COINS; i++) {
      digdash_coin_t* c = &g->coins[i];
      if (c->value) continue;
      memset(c, 0, sizeof(*c));
      c->x = x - Q;
      c->y = y - 2 * Q;
      c->vx = rnd_range(&g->rng, -90, 90);
      c->vy = -rnd_range(&g->rng, 330, 520);
      c->value = (uint8_t)value;
      break;
    }
}

static void kill(digdash_t* g, int i, int coins) {
  digdash_thing_t* t = &g->things[i];
  int w, h;
  thing_size(t, &w, &h);
  LOG_D(TAG, "%s down: %d coins ×%d", digdash_kind_name(t->kind), coins, clampi(g->chain, 1, DIGDASH_CHAIN_MAX));
  static const rgb_t C[] = {{0, 0, 0}, {175, 95, 235}, {235, 80, 130}, {140, 170, 230}, {255, 140, 40}, {170, 110, 60}, {190, 130, 60}};
  puff(g, (int)(t->x >> 8) + w / 2, (int)(t->y >> 8) + h / 2, C[t->kind]);
  drop_coins(g, t->x + (w / 2) * Q, t->y, coins);
  t->kind = THING_NONE;
}

// Coins that come out of a mound without (yet) destroying it (a dig).
static void dig(digdash_t* g, int i, int coins) {
  digdash_thing_t* t = &g->things[i];
  int w, h;
  thing_size(t, &w, &h);
  drop_coins(g, t->x + (w / 2) * Q, t->y, coins);
  if (--t->hp <= 0) {
    puff(g, (int)(t->x >> 8) + w / 2, (int)(t->y >> 8) + h / 2, rgb(170, 110, 60));
    t->kind = THING_NONE;
  } else {
    t->y += Q;  // the pile is lower now
    t->flash = 3;
  }
}

void digdash_clear(digdash_t* g) {
  memset(g->things, 0, sizeof(g->things));
  memset(g->coins, 0, sizeof(g->coins));
  memset(g->seeds, 0, sizeof(g->seeds));
}
int digdash_alive(const digdash_t* g, digdash_kind_t kind) {
  int n = 0;
  for (int i = 0; i < DIGDASH_THINGS; i++) n += g->things[i].kind && (!kind || g->things[i].kind == kind);
  return n;
}
int digdash_coins_out(const digdash_t* g) {
  int n = 0;
  for (int i = 0; i < DIGDASH_COINS; i++) n += g->coins[i].value != 0;
  return n;
}
int digdash_spawn(digdash_t* g, digdash_kind_t kind, int screen_x, int row) {
  int i = spawn_at(g, kind, (int32_t)scroll_col(g) + screen_x, row);
  if (i >= 0) {
    g->things[i].x = (int32_t)g->scroll_q + screen_x * Q;  // exactly at that screen column
    g->things[i].t = 0;
  }
  return i;
}
static int seed_speed(const digdash_t* g) { return 150 + level(scroll_col(g)) * 14; }
int digdash_shoot(digdash_t* g, int screen_x, int row) {
  for (int i = 0; i < DIGDASH_SEEDS; i++)
    if (!g->seeds[i].used) {
      g->seeds[i] = (digdash_seed_t){.x = (int32_t)g->scroll_q + screen_x * Q, .y = row * Q, .vx = -seed_speed(g), .used = true};
      return i;
    }
  return -1;
}

int digdash_hero_sx(const digdash_t* g) { return to_screen(g, g->x); }
int digdash_hero_sy(const digdash_t* g) { return (int)(g->y >> 8); }

// ---------------------------------------------------------------- the run

static bool ground_under(const digdash_t* g, int sx) {
  for (int k = 0; k < DIGDASH_HERO_W; k++)
    if (!digdash_floor_at(g, sx + k)) return false;
  return true;
}

static void place_hero(digdash_t* g, int sx) {
  for (int x = sx; x < 56; x++)  // the first spot from sx on with ground under all of you
    if (ground_under(g, x)) {
      sx = x;
      break;
    }
  g->x = (int32_t)g->scroll_q + sx * Q;
  g->vy = 0;
  g->pogo = false;
  g->jumping = false;
  g->chain = 0;
  g->knock = 0;
}

void digdash_reset(digdash_t* g, uint32_t seed) {
  int best = g->best;
  memset(g, 0, sizeof(*g));
  g->best = best;
  g->seed = seed ? seed : 1;
  g->rng = g->seed;
  g->state = DIGDASH_TITLE;
  g->lives = DIGDASH_LIVES;
  g->ground = GROUND_START;
  g->facing = 1;
  fill(g);
  place_hero(g, 10);
  g->y = (digdash_floor_at(g, 10) - DIGDASH_HERO_H) * Q;
  g->on_ground = true;
  LOG_I(TAG, "new run (seed 0x%08x, best %d)", (unsigned)g->seed, g->best);
}

static void start(digdash_t* g, uint32_t now) {
  g->state = DIGDASH_PLAYING;
  g->sim_t = now;
  LOG_I(TAG, "start: %d hearts", g->lives);
}

void digdash_pause(digdash_t* g) {
  if (g->state != DIGDASH_PLAYING) return;
  g->state = DIGDASH_PAUSED;
  LOG_I(TAG, "paused (column %u, gold %d)", (unsigned)scroll_col(g), g->score);
}
bool digdash_running(const digdash_t* g) { return g->state == DIGDASH_PLAYING; }

static void game_over(digdash_t* g, uint32_t t, int* ev) {
  g->state = DIGDASH_OVER;
  g->ended_at = t;
  g->new_best = g->score > g->best;
  if (g->new_best) g->best = g->score;
  *ev |= DIGDASH_EV_OVER;
  LOG_I(TAG, "game over: gold %d (best %d%s), %d bounces, best chain %d, column %u", g->score, g->best,
        g->new_best ? ", NEW" : "", g->bounces, g->best_chain, (unsigned)scroll_col(g));
}

// Lose a heart. `respawn` = fell in a pit (back on safe ground); else knocked back where you are.
static void lose_heart(digdash_t* g, uint32_t t, int* ev, bool respawn, const char* why) {
  if (!respawn && (int32_t)(t - g->invuln_until) < 0) return;
  g->lives--;
  g->chain = 0;
  g->pogo = false;
  g->jumping = false;
  *ev |= DIGDASH_EV_HURT;
  LOG_I(TAG, "hurt (%s): %d hearts left", why, g->lives);
  puff(g, (int)(g->x >> 8) + 2, digdash_hero_sy(g) + 4, rgb(255, 60, 60));
  if (g->lives <= 0) {
    game_over(g, t, ev);
    return;
  }
  g->invuln_until = t + DIGDASH_INVULN_MS;
  g->on_ground = false;
  if (respawn) {  // back on solid ground, standing (not dropped mid-air next to the pit again)
    place_hero(g, 6);
    g->y = (digdash_floor_at(g, digdash_hero_sx(g)) - DIGDASH_HERO_H) * Q;
    g->on_ground = true;
    g->air = 0;
    LOG_I(TAG, "respawn at screen column %d", digdash_hero_sx(g));
  } else {
    g->vy = -420;
    g->knock = KNOCK_TICKS;
  }
}

bool digdash_press(digdash_t* g, button_t b, uint32_t now) {
  switch (g->state) {
    case DIGDASH_TITLE:
      if (b == BTN_CROSS || b == BTN_CIRCLE) {
        start(g, now);
        return true;
      }
      return false;
    case DIGDASH_PAUSED:
      if (b == BTN_OPTIONS || b == BTN_CROSS || b == BTN_CIRCLE) {
        g->state = DIGDASH_PLAYING;
        g->sim_t = now;
        LOG_I(TAG, "resumed");
        return true;
      }
      return false;
    case DIGDASH_OVER:
      if ((b == BTN_CROSS || b == BTN_CIRCLE) && (int32_t)(now - g->ended_at) >= DIGDASH_GUARD_MS) {
        digdash_reset(g, g->rng ^ now);
        start(g, now);
        return true;
      }
      return false;
    case DIGDASH_PLAYING:
      switch (b) {
        case BTN_OPTIONS: digdash_pause(g); return true;
        case BTN_CROSS: g->jump_buf = now | 1; return true;
        case BTN_DOWN:
          if (!g->on_ground && !g->pogo) {
            g->pogo = true;
            g->jumping = false;
            LOG_D(TAG, "shovel down");
          }
          return true;
        case BTN_UP: g->pogo = false; return true;
        case BTN_CIRCLE:  // the shovel swipe (the app puts it on the bottom face button)
        case BTN_SQUARE:
          if (!g->swipe_cool) {
            g->swipe = DIGDASH_SWIPE_TICKS;
            g->swipe_cool = DIGDASH_SWIPE_COOL;
            g->swing_id = (uint8_t)(g->swing_id + 1 ? g->swing_id + 1 : 1);
            LOG_D(TAG, "shovel swipe %u (facing %s)", g->swing_id, g->facing < 0 ? "left" : "right");
          } else {
            LOG_D(TAG, "swipe refused: cooling down (%u ticks)", g->swipe_cool);
          }
          return true;
        case BTN_LEFT: g->pulse_until[0] = now + DIGDASH_PULSE_MS; g->pulse_until[1] = 0; return true;
        case BTN_RIGHT: g->pulse_until[1] = now + DIGDASH_PULSE_MS; g->pulse_until[0] = 0; return true;
        default: return false;
      }
  }
  return false;
}

void digdash_set_held(digdash_t* g, uint32_t held_roles, int lx, uint32_t now) {
  (void)now;
  g->held = held_roles;
  g->lx = (int16_t)lx;
}

static bool held(const digdash_t* g, button_t b) { return (g->held & (uint32_t)b) != 0; }  // roles are bit masks
static bool buffered(const digdash_t* g, uint32_t t) {
  return g->jump_buf && (int32_t)(t - g->jump_buf) <= DIGDASH_BUFFER_MS;
}

// ---------------------------------------------------------------- one step

static int hero_h(const digdash_t* g) { return g->pogo ? DIGDASH_POGO_H : DIGDASH_HERO_H; }

static void move_hero_x(digdash_t* g, uint32_t t) {
  int dir = 0;
  if (g->knock) {
    g->knock--;
    dir = -g->facing;  // knocked back, away from what you faced
  } else {
    bool l = g->lx < -160 || held(g, BTN_LEFT) || (int32_t)(t - g->pulse_until[0]) < 0;
    bool r = g->lx > 160 || held(g, BTN_RIGHT) || (int32_t)(t - g->pulse_until[1]) < 0;
    dir = l == r ? 0 : l ? -1 : 1;
    if (dir && dir != g->facing) {
      LOG_D(TAG, "turn %s (stick %d, held 0x%05x, pulse %s)", dir < 0 ? "left" : "right", g->lx, (unsigned)g->held,
            (int32_t)(t - g->pulse_until[dir < 0 ? 0 : 1]) < 0 ? "yes" : "no");
      g->facing = (int8_t)dir;
    }
  }
  if (!dir) return;
  int32_t nx = g->x + dir * DIGDASH_WALK;
  if (nx < (int32_t)g->scroll_q) nx = (int32_t)g->scroll_q;  // the camera never goes back: the left edge is a wall
  int body_bot = (int)(g->y >> 8) + DIGDASH_HERO_H;  // first row under the body
  if (nx > g->x) {  // a wall ahead (a step up of more than 2 px)
    int32_t cr = (nx >> 8) + DIGDASH_HERO_W - 1;
    int f = floor_col(g, cr);
    if (f && f < body_bot - 2) nx = (cr - DIGDASH_HERO_W + 1) * Q - 1;
  } else if (nx < g->x) {
    int32_t cl = nx >> 8;
    int f = floor_col(g, cl);
    if (f && f < body_bot - 2) nx = (cl + 1) * Q;
  }
  if (g->on_ground) g->walked = (uint16_t)(g->walked + (uint16_t)iabs((int)((nx >> 8) - (g->x >> 8))));
  g->x = nx;
  // the camera follows you forward
  int32_t cam = g->x - DIGDASH_CAM_X * Q;
  if (cam > (int32_t)g->scroll_q) g->scroll_q = (uint32_t)cam;
}

static void do_bounce(digdash_t* g, uint32_t t, int i, int top, int* ev) {
  digdash_thing_t* th = &g->things[i];
  bool high = held(g, BTN_CROSS) || buffered(g, t);
  g->vy = -(high ? DIGDASH_BOUNCE_HIGH : DIGDASH_BOUNCE);
  g->y = (top - DIGDASH_POGO_H) * Q;
  g->jump_buf = 0;
  g->chain++;
  g->bounces++;
  if (g->chain > g->best_chain) g->best_chain = g->chain;
  g->squash = 2;
  g->freeze = FREEZE_TICKS;
  *ev |= DIGDASH_EV_BOUNCE;
  puff(g, (int)(g->x >> 8) + 2, top, rgb(230, 210, 170));
  LOG_D(TAG, "bounce on %s (%s, chain %d)", digdash_kind_name(th->kind), high ? "high" : "low", g->chain);
  switch (th->kind) {
    case THING_SLIME: kill(g, i, 2); break;
    case THING_BAT: kill(g, i, 2); break;
    case THING_SPITTER: kill(g, i, 3); break;
    case THING_BEETLE:
      if (th->stun) kill(g, i, 5);
      else th->flash = 3;  // tink: armour
      break;
    case THING_MOUND: dig(g, i, 3); break;
    case THING_CRATE: kill(g, i, 4); break;
    default: break;
  }
}

// The shovel (pogo) and the body against things. Returns true if it bounced.
static bool hit_things(digdash_t* g, uint32_t t, int prev_y, int* ev) {
  int hx = (int)(g->x >> 8), hy = (int)(g->y >> 8);
  if (g->pogo && g->vy > 0) {
    int tip_prev = prev_y + DIGDASH_POGO_H - 1;  // the blade's bottom row before this step
    for (int i = 0; i < DIGDASH_THINGS; i++) {
      digdash_thing_t* th = &g->things[i];
      if (!th->kind) continue;
      int w, h, tx = (int)(th->x >> 8), ty = (int)(th->y >> 8);
      thing_size(th, &w, &h);
      // forgiving: the whole blade + your boots, "from above" within 2 rows
      if (!overlap(hx, hy + 7, DIGDASH_HERO_W, 5, tx, ty, w, h) || tip_prev > ty + 2) continue;
      do_bounce(g, t, i, ty, ev);
      return true;
    }
  }
  if ((int32_t)(t - g->invuln_until) < 0) return false;
  for (int i = 0; i < DIGDASH_THINGS; i++) {
    digdash_thing_t* th = &g->things[i];
    if (!th->kind || th->kind == THING_MOUND || th->kind == THING_CRATE) continue;
    if (th->kind == THING_BEETLE && th->stun) continue;  // on its back: harmless
    int w, h;
    thing_size(th, &w, &h);
    if (overlap(hx, hy, DIGDASH_HERO_W, DIGDASH_HERO_H, (int)(th->x >> 8), (int)(th->y >> 8), w, h)) {
      lose_heart(g, t, ev, false, digdash_kind_name(th->kind));
      return false;
    }
  }
  return false;
}

static int ground_top(const digdash_t* g) {
  int c0 = (int)(g->x >> 8), top = 99;
  for (int k = 0; k < DIGDASH_HERO_W; k++) {
    int f = floor_col(g, c0 + k);
    if (f && f < top) top = f;
  }
  return top;
}

static void move_hero_y(digdash_t* g, uint32_t t, int* ev) {
  // jump: on the ground, or just off a ledge (coyote), with a fresh press (buffered)
  if (buffered(g, t) && (g->on_ground || (g->air <= DIGDASH_COYOTE_TICKS && !g->jumping && g->vy >= 0 && !g->pogo))) {
    g->vy = -DIGDASH_JUMP;
    g->on_ground = false;
    g->jumping = true;
    g->jump_seen = held(g, BTN_CROSS);
    g->jump_buf = 0;
    g->air = DIGDASH_COYOTE_TICKS + 1;
    *ev |= DIGDASH_EV_JUMP;
    LOG_D(TAG, "jump (%s, facing %s, held 0x%05x)", g->jump_seen ? "✕ held: release cuts it" : "a press: full height",
          g->facing < 0 ? "left" : "right", (unsigned)g->held);
  }
  if (g->jumping) {  // variable height: let go of ✕ and the rise is cut short (a keyboard press never "lets go")
    if (held(g, BTN_CROSS)) g->jump_seen = true;
    else if (g->jump_seen && g->vy < -DIGDASH_JUMP_CUT) {
      g->vy = -DIGDASH_JUMP_CUT;
      LOG_D(TAG, "✕ released: short hop");
    }
    if (g->vy >= 0) g->jumping = false;
  }
  if (!g->on_ground && g->pogo == false && held(g, BTN_DOWN)) {
    g->pogo = true;  // a real controller: holding ↓ in the air works too
    g->jumping = false;
  }
  int prev_y = (int)(g->y >> 8);
  g->vy += DIGDASH_GRAVITY;
  if (g->vy > DIGDASH_VY_MAX) g->vy = DIGDASH_VY_MAX;
  int32_t prev_bot = g->y + hero_h(g) * Q;
  g->y += g->vy;
  if (g->y < -8 * Q) {  // a big bounce can pop you a little way off the top of the screen, never further
    g->y = -8 * Q;
    if (g->vy < 0) g->vy = 0;
  }
  if (hit_things(g, t, prev_y, ev)) return;
  if (g->state != DIGDASH_PLAYING) return;
  int top = ground_top(g);
  int32_t bot = g->y + hero_h(g) * Q;
  bool was_ground = g->on_ground;
  g->on_ground = false;
  if (g->vy >= 0 && top != 99 && bot >= top * Q && prev_bot <= (top + 2) * Q) {
    g->y = (top - DIGDASH_HERO_H) * Q;
    g->vy = 0;
    g->on_ground = true;
    g->air = 0;
    if (!was_ground) {
      if (g->pogo) LOG_D(TAG, "shovel hit the ground: chain %d ends", g->chain);
      g->pogo = false;
      g->chain = 0;
      g->squash = 2;
      g->jumping = false;
      puff(g, (int)(g->x >> 8) + 2, top - 1, rgb(140, 90, 60));
    }
  } else if (g->air < 255) {
    g->air++;
  }
  if (g->y > PIT_DEATH_Y * Q) lose_heart(g, t, ev, true, "fell in a pit");
}

static void swipe_hits(digdash_t* g, int* ev) {
  if (!g->swipe) return;
  g->swipe--;
  const int SW = 8, SH = 11;  // the shovel's reach in front of you
  int hx = g->facing > 0 ? (int)(g->x >> 8) + DIGDASH_HERO_W : (int)(g->x >> 8) - SW, hy = (int)(g->y >> 8) - 1;
  for (int i = 0; i < DIGDASH_THINGS; i++) {
    digdash_thing_t* th = &g->things[i];
    if (!th->kind || th->swing == g->swing_id) continue;
    int w, h;
    thing_size(th, &w, &h);
    if (!overlap(hx, hy, SW, SH, (int)(th->x >> 8), (int)(th->y >> 8), w, h)) continue;
    th->swing = g->swing_id;
    *ev |= DIGDASH_EV_SWIPE;
    LOG_D(TAG, "swipe hits %s", digdash_kind_name(th->kind));
    switch (th->kind) {
      case THING_SLIME:
      case THING_BAT: kill(g, i, 1); break;
      case THING_SPITTER: kill(g, i, 2); break;
      case THING_BEETLE:
        if (th->stun) {
          kill(g, i, 3);
        } else {
          th->stun = DIGDASH_STUN_TICKS;
          th->flash = 3;
          th->x += g->facing * 3 * Q;  // knocked back
          LOG_I(TAG, "beetle flipped");
        }
        break;
      case THING_MOUND: dig(g, i, 1); break;
      case THING_CRATE: kill(g, i, 4); break;
      default: break;
    }
  }
  for (int i = 0; i < DIGDASH_SEEDS; i++) {
    digdash_seed_t* s = &g->seeds[i];
    if (!s->used || s->friendly) continue;
    if (!overlap(hx, hy, SW, SH, (int)(s->x >> 8), (int)(s->y >> 8), 2, 1)) continue;
    s->friendly = true;
    s->vx = g->facing * (iabs(s->vx) * 3 / 2 + 64);
    *ev |= DIGDASH_EV_SWIPE;
    LOG_I(TAG, "seed knocked back");
  }
}

static void update_things(digdash_t* g) {
  int d = level(scroll_col(g));
  for (int i = 0; i < DIGDASH_THINGS; i++) {
    digdash_thing_t* th = &g->things[i];
    if (!th->kind) continue;
    if (th->flash) th->flash--;
    int w, h;
    thing_size(th, &w, &h);
    int sx = to_screen(g, th->x);
    if (sx < -w - 2) {  // gone off the left edge (the camera never comes back)
      th->kind = THING_NONE;
      continue;
    }
    if (sx > 70) continue;  // asleep until it's nearly on screen
    th->t++;
    switch (th->kind) {
      case THING_SLIME:
      case THING_BEETLE: {
        if (th->stun) {
          th->stun--;
          break;
        }
        int32_t nx = th->x + th->vx;
        int32_t front = th->vx < 0 ? (nx >> 8) : (nx >> 8) + w - 1;
        int here = floor_col(g, (th->x >> 8) + w / 2);
        if (floor_col(g, front) != here || !here || (th->vx < 0 && to_screen(g, nx) < 0)) th->vx = -th->vx;  // turn round
        else th->x = nx;
        int f = floor_col(g, (th->x >> 8) + w / 2);
        if (f) th->y = (f - h) * Q;
        break;
      }
      case THING_BAT:
        th->x += th->vx;
        th->y = (th->base_y * Q) + sin64((uint32_t)th->t * 5) * 2 * Q / 64;
        break;
      case THING_SPITTER: {
        int period = 80 - d * 6;
        if (period < 50) period = 50;
        if (sx >= 4 && sx <= 60 && th->t % period == 0) {
          int dir = g->x < th->x ? -1 : 1;  // spits at you, whichever side you're on
          for (int k = 0; k < DIGDASH_SEEDS; k++)
            if (!g->seeds[k].used) {
              g->seeds[k] = (digdash_seed_t){.x = dir < 0 ? th->x - Q : th->x + w * Q, .y = th->y + Q,
                                             .vx = dir * seed_speed(g), .used = true};
              LOG_D(TAG, "spitter fires");
              break;
            }
        }
        break;
      }
      default: break;
    }
  }
}

static void update_seeds(digdash_t* g, uint32_t t, int* ev) {
  int hx = (int)(g->x >> 8), hy = (int)(g->y >> 8);
  for (int i = 0; i < DIGDASH_SEEDS; i++) {
    digdash_seed_t* s = &g->seeds[i];
    if (!s->used) continue;
    s->x += s->vx;
    int sx = (int)(s->x >> 8), sy = (int)(s->y >> 8);
    int scr = to_screen(g, s->x);
    if (scr < -3 || scr > 70 || (floor_col(g, sx) && sy >= floor_col(g, sx))) {  // off screen, or into a wall
      s->used = false;
      continue;
    }
    if (!s->friendly) {
      if ((int32_t)(t - g->invuln_until) >= 0 && overlap(sx, sy, 2, 1, hx, hy, DIGDASH_HERO_W, DIGDASH_HERO_H)) {
        s->used = false;
        lose_heart(g, t, ev, false, "seed");
        if (g->state != DIGDASH_PLAYING) return;
      }
      continue;
    }
    for (int k = 0; k < DIGDASH_THINGS; k++) {
      digdash_thing_t* th = &g->things[k];
      if (!th->kind || th->kind == THING_MOUND) continue;
      int w, h;
      thing_size(th, &w, &h);
      if (!overlap(sx, sy, 2, 1, (int)(th->x >> 8), (int)(th->y >> 8), w, h)) continue;
      LOG_I(TAG, "a knocked-back seed takes out a %s", digdash_kind_name(th->kind));
      kill(g, k, th->kind == THING_SPITTER ? 4 : 2);
      s->used = false;
      break;
    }
  }
}

static void update_coins(digdash_t* g, int* ev) {
  int hx = (int)(g->x >> 8) - 1, hy = (int)(g->y >> 8) - 1;
  for (int i = 0; i < DIGDASH_COINS; i++) {
    digdash_coin_t* c = &g->coins[i];
    if (!c->value) continue;
    c->age++;
    if (c->vy || c->vx) {
      c->vy += DIGDASH_GRAVITY;
      if (c->vy > DIGDASH_VY_MAX) c->vy = DIGDASH_VY_MAX;
      c->x += c->vx;
      c->y += c->vy;
      int cx = (int)(c->x >> 8) + 1, cy = (int)(c->y >> 8);
      int f = floor_col(g, cx);
      if (f && c->vy > 0 && cy + 3 >= f && cy + 3 <= f + 4) {
        c->y = (f - 3) * Q;
        if (!c->bounced) {  // one little bounce, then it rests
          c->vy = -c->vy / 3;
          c->vx /= 2;
          c->bounced = 1;
        } else {
          c->vy = 0;
          c->vx = 0;
        }
      }
    }
    int scr = to_screen(g, c->x);
    if ((c->y >> 8) > 33 || scr < -3 || c->age > COIN_LIFE) {
      c->value = 0;
      continue;
    }
    if (c->age >= COIN_POP_TICKS &&
        overlap((int)(c->x >> 8), (int)(c->y >> 8), 3, 3, hx, hy, DIGDASH_HERO_W + 2, hero_h(g) + 2)) {
      g->score += c->value;
      *ev |= DIGDASH_EV_COIN;
      c->value = 0;
    }
  }
}

static void step(digdash_t* g, uint32_t t, int* ev) {
  for (int i = 0; i < DIGDASH_PUFFS; i++)
    if (g->puffs[i].age && ++g->puffs[i].age > 10) g->puffs[i].age = 0;
  if (g->freeze) {  // hit-stop: the world holds still for a beat after a bounce
    g->freeze--;
    return;
  }
  g->steps++;
  if (g->squash) g->squash--;
  if (g->swipe_cool) g->swipe_cool--;
  move_hero_x(g, t);
  fill(g);
  move_hero_y(g, t, ev);
  if (g->state != DIGDASH_PLAYING) return;
  swipe_hits(g, ev);
  update_things(g);
  update_seeds(g, t, ev);
  if (g->state != DIGDASH_PLAYING) return;
  update_coins(g, ev);
}

int digdash_tick(digdash_t* g, uint32_t now) {
  int ev = 0;
  if (g->state == DIGDASH_OVER) {  // let the puffs finish
    for (; (int32_t)(now - g->sim_t) >= DIGDASH_TICK_MS; g->sim_t += DIGDASH_TICK_MS)
      for (int i = 0; i < DIGDASH_PUFFS; i++)
        if (g->puffs[i].age && ++g->puffs[i].age > 10) g->puffs[i].age = 0;
    return 0;
  }
  if (g->state != DIGDASH_PLAYING) return 0;
  if (!g->started_ev) {
    ev |= DIGDASH_EV_START;
    g->started_ev = true;
  }
  if ((int32_t)(now - g->sim_t) > 500) g->sim_t = now - 500;  // a long stall: don't fast-forward forever
  while ((int32_t)(now - g->sim_t) >= DIGDASH_TICK_MS && g->state == DIGDASH_PLAYING) {
    g->sim_t += DIGDASH_TICK_MS;
    step(g, g->sim_t, &ev);
  }
  if (g->state == DIGDASH_OVER) g->sim_t = now;
  return ev;
}

// ---------------------------------------------------------------- drawing

static const rgb_t C_RULE = {70, 40, 80};
static const rgb_t C_GOLD = {255, 200, 40};

static const rgb_t C_OUTLINE = {18, 14, 30};

// A one-colour sprite with a dark outline (so it reads over the sky, the trees and the grass).
static void sprite(fb_t* fb, const char* const* rows, int w, int h, int x, int y, rgb_t c, bool flip) {
  for (int r = 0; r < h; r++) {
    const char* row = rows[flip ? h - 1 - r : r];
    for (int k = 0; k < w; k++)
      if (row[k] == '#') {
        fb_px(fb, x + k - 1, y + r, C_OUTLINE);
        fb_px(fb, x + k + 1, y + r, C_OUTLINE);
        fb_px(fb, x + k, y + r - 1, C_OUTLINE);
      }
  }
  for (int r = 0; r < h; r++) {
    const char* row = rows[flip ? h - 1 - r : r];
    for (int k = 0; k < w; k++)
      if (row[k] == '#') fb_px(fb, x + k, y + r, c);
  }
}

static uint32_t hash2(uint32_t a, uint32_t b) {
  uint32_t h = a * 2654435761u ^ (b + 0x9e3779b9u + (a << 6) + (a >> 2));
  h ^= h >> 15;
  h *= 0x2c1b3c6du;
  return h ^ (h >> 12);
}

// Daylight: a banded blue sky, drifting clouds, two layers of pine forest (far and pale, near and dark), then
// grass-topped earth. Each layer moves at its own speed (parallax) so walking reads as depth.
static void pine(fb_t* fb, int cx, int base, int h, rgb_t c, rgb_t lit) {
  for (int r = 0; r < h; r++) {
    int half = (r * 3 / 4 + 1) / 2 + (r % 3 == 2 ? 1 : 0);  // a stepped cone: wider every few rows
    for (int dx = -half; dx <= half; dx++) fb_px(fb, cx + dx, base - h + r, dx == -half && r > 1 ? lit : c);
  }
  fb_px(fb, cx, base, rgb(70, 45, 30));  // trunk
}

static void draw_backdrop(const digdash_t* g, fb_t* fb, uint32_t now) {
  (void)now;
  uint32_t col = scroll_col(g);
  for (int y = 0; y < 32; y++) {  // sky bands, deeper at the top
    rgb_t c = y < 8 ? rgb(40, 105, 215) : y < 13 ? rgb(65, 140, 235) : y < 18 ? rgb(95, 170, 245) : rgb(130, 195, 250);
    fb_rect(fb, 0, y, 64, 1, c);
  }
  for (int k = -1; k < 5; k++) {  // clouds, one per 20-column cell at 1/8 speed
    uint32_t cell = col / 8 / 20 + (uint32_t)(k + 1);
    uint32_t h = hash2(cell, 77);
    int cx = (int)(cell * 20) - (int)(col / 8) + (int)(h % 8);
    int cy = 7 + (int)((h >> 8) % 6), w = 8 + (int)((h >> 12) % 6);
    fb_rect(fb, cx, cy, w, 2, rgb(235, 245, 255));
    fb_rect(fb, cx + 2, cy - 1, w - 5, 1, rgb(255, 255, 255));
    fb_rect(fb, cx + 1, cy + 2, w - 2, 1, rgb(170, 205, 245));  // shaded underside
  }
  for (int layer = 0; layer < 2; layer++) {  // pines: far (pale, 1/4 speed) then near (dark, 1/2 speed)
    int div = layer ? 2 : 4, spacing = layer ? 13 : 9;
    rgb_t c = layer ? rgb(25, 110, 75) : rgb(70, 150, 140), lit = layer ? rgb(55, 150, 90) : rgb(110, 180, 165);
    int base = layer ? 26 : 23;
    uint32_t off = col / (uint32_t)div;
    for (int k = -1; k < 64 / spacing + 2; k++) {
      uint32_t idx = off / (uint32_t)spacing + (uint32_t)(k + 1);
      uint32_t h = hash2(idx, 31u + (uint32_t)layer);
      int cx = (int)(idx * (uint32_t)spacing) - (int)off + (int)(h % 4);
      int th = (layer ? 11 : 8) + (int)((h >> 6) % 4);
      pine(fb, cx, base, th, c, lit);
    }
    if (!layer) fb_rect(fb, 0, base, 64, 32 - base, rgb(60, 135, 125));  // the far forest floor
  }
}

static void draw_ground(const digdash_t* g, fb_t* fb) {
  uint32_t col = scroll_col(g);
  for (int x = 0; x < 64; x++) {
    uint32_t wc = col + (uint32_t)x;
    int f = g->floor_[wc & RING_MASK];
    if (!f) continue;
    int fl = g->floor_[(wc - 1) & RING_MASK], fr = g->floor_[(wc + 1) & RING_MASK];
    bool edge_l = !fl || fl > f, edge_r = !fr || fr > f;  // an exposed side: a cliff face
    uint32_t h = hash2(wc, 5);
    int drip = 1 + (int)(h % 3 == 0) + (int)(h % 7 == 0);  // grass hangs a little lower here and there
    for (int y = f; y < 32; y++) {
      int d = y - f;
      rgb_t c;
      if (d == 0) c = h % 5 == 0 ? rgb(170, 240, 90) : rgb(110, 215, 60);  // grass top (lit tufts)
      else if (d <= drip) c = rgb(45, 160, 45);
      else if (edge_l || edge_r) c = rgb(95, 55, 25);  // cliff face: darker
      else c = (hash2(wc, (uint32_t)y) % 5 == 0) ? rgb(120, 72, 32) : (y % 3 == 0 && h % 2) ? rgb(185, 120, 50) : rgb(160, 100, 42);
      fb_px(fb, x, y, c);
    }
    if (h % 9 == 0 && !edge_l && !edge_r) fb_px(fb, x, f - 1, rgb(110, 215, 60));  // a blade of grass sticking up
  }
}

static void draw_things(const digdash_t* g, fb_t* fb, uint32_t now) {
  for (int i = 0; i < DIGDASH_THINGS; i++) {
    const digdash_thing_t* th = &g->things[i];
    if (!th->kind) continue;
    int x = to_screen(g, th->x), y = (int)(th->y >> 8);
    if (x > 64 || x < -8) continue;
    bool white = th->flash > 0;
    rgb_t W = rgb(255, 255, 255);
    switch (th->kind) {
      case THING_SLIME: {
        bool hop = th->t % 36 < 6;
        static const char* const A[] = {".###.", "#####", "#####"};
        static const char* const B[] = {"..#..", ".###.", "#####"};
        sprite(fb, hop ? B : A, 5, 3, x, y, white ? W : rgb(175, 95, 235), false);
        if (!white) {
          int ex = th->vx < 0 ? x + 1 : x + 3;  // its eye looks the way it walks
          fb_px(fb, ex, y + 1, rgb(255, 255, 255));
          fb_px(fb, x + (th->vx < 0 ? 0 : 4), y + 2, rgb(100, 40, 150));
        }
        break;
      }
      case THING_BAT: {
        static const char* const UP[] = {"#...#", "##.##", ".###."};
        static const char* const DN[] = {".....", ".###.", "#.#.#"};
        sprite(fb, (th->t / 4) % 2 ? UP : DN, 5, 3, x, y, white ? W : rgb(235, 80, 130), false);
        if (!white) fb_px(fb, x + 2, y + ((th->t / 4) % 2 ? 2 : 1), rgb(255, 230, 120));  // its eye
        break;
      }
      case THING_BEETLE: {
        static const char* const S[] = {"..##..", ".####.", "######", ".#..#."};
        bool blink = th->stun && th->stun < 30 && (now / 100) % 2;
        rgb_t c = white ? W : th->stun ? rgb(90, 110, 160) : rgb(130, 160, 220);
        if (!blink) sprite(fb, S, 6, 4, x, y, c, th->stun > 0);
        if (!white && !th->stun) {
          fb_px(fb, x + 2, y, rgb(230, 240, 255));  // the shell's shine
          fb_px(fb, x + (th->vx < 0 ? 0 : 5), y + 2, rgb(40, 50, 90));
        }
        if (th->stun && !blink && (now / 120) % 2) {  // legs wiggling
          fb_px(fb, x + 1, y, rgb(200, 200, 230));
          fb_px(fb, x + 4, y, rgb(200, 200, 230));
        }
        break;
      }
      case THING_SPITTER: {
        bool ready = th->t % 80 > 64;
        rgb_t bulb = white ? W : ready ? rgb(255, 220, 100) : rgb(255, 140, 40);
        fb_rect(fb, x + 1, y, 2, 1, bulb);
        fb_rect(fb, x, y + 1, 4, 2, bulb);
        int mx = g->x < th->x ? x : x + 3;  // its mouth faces you
        fb_px(fb, mx, y + 1, rgb(110, 20, 10));
        fb_px(fb, x + 2, y + 3, rgb(60, 170, 60));
        fb_px(fb, x + 2, y + 4, rgb(60, 170, 60));
        fb_rect(fb, x + 1, y + 5, 3, 1, rgb(40, 120, 40));
        fb_px(fb, x + 3, y + 4, rgb(40, 140, 40));  // a leaf
        break;
      }
      case THING_MOUND: {
        static const char* const BIG[] = {"...#...", "..###..", ".#####.", "#######"};
        static const char* const LOW[] = {"..###..", ".#####.", "#######"};
        rgb_t c = white ? W : rgb(160, 100, 55);
        if (th->hp > 1) sprite(fb, BIG, 7, 4, x, y, c, false);
        else sprite(fb, LOW, 7, 3, x, y, c, false);
        int top = th->hp > 1 ? 1 : 0;
        if (!white) fb_px(fb, x + 2, y + top + 1, rgb(110, 65, 35));
        if ((now / 250 + (uint32_t)i) % 4 == 0) fb_px(fb, x + 3, y + top + 1, C_GOLD);  // a glint of gold
        break;
      }
      case THING_CRATE: {
        rgb_t edge = white ? W : rgb(190, 130, 60), in = rgb(100, 62, 28), cross = rgb(150, 95, 45);
        fb_rect(fb, x, y, 5, 5, edge);
        fb_rect(fb, x + 1, y + 1, 3, 3, in);
        fb_px(fb, x + 1, y + 1, cross);
        fb_px(fb, x + 2, y + 2, cross);
        fb_px(fb, x + 3, y + 3, cross);
        break;
      }
      default: break;
    }
  }
}

static void draw_coins(const digdash_t* g, fb_t* fb, uint32_t now) {
  for (int i = 0; i < DIGDASH_COINS; i++) {
    const digdash_coin_t* c = &g->coins[i];
    if (!c->value) continue;
    if (c->age > COIN_LIFE - 60 && (now / 80) % 2) continue;  // about to vanish
    int x = to_screen(g, c->x), y = (int)(c->y >> 8);
    bool edge_on = (c->age / 4 + (uint32_t)i) % 4 == 0;  // spinning: edge-on for a moment
    rgb_t gold = c->value >= 3 ? rgb(255, 235, 110) : C_GOLD;
    if (edge_on) {
      fb_rect(fb, x + 1, y, 1, 3, gold);
    } else {
      fb_px(fb, x + 1, y, gold);
      fb_rect(fb, x, y + 1, 3, 1, gold);
      fb_px(fb, x + 1, y + 2, rgb(200, 140, 20));
      fb_px(fb, x + 1, y + 1, rgb(255, 255, 220));
    }
  }
  for (int i = 0; i < DIGDASH_SEEDS; i++) {
    const digdash_seed_t* s = &g->seeds[i];
    if (!s->used) continue;
    int x = to_screen(g, s->x), y = (int)(s->y >> 8);
    fb_px(fb, x, y, s->friendly ? rgb(255, 255, 255) : rgb(200, 255, 90));
    fb_px(fb, x + 1, y, s->friendly ? rgb(150, 200, 255) : rgb(90, 160, 40));
  }
}

// The hero. Frames are 10 wide; the body is columns 1..5 (facing right), the shovel to the right of it. Legend:
//   H hard hat (+ two horns, HORNS: N bone, n tip)  L lamp  S skin  E eye  T tunic  t tunic shade  D backpack  B belt  P trousers  K boots
//   W shovel handle  M shovel blade  m blade shade  G grip
// Standing, the big shovel is held upright beside you, blade up (4 rows of steel); pogo, it points straight down
// under your boots (a 5-wide blade); swiping, it comes from SWIPE_UP / SWIPE_OUT.
static const char* const HERO_STAND[] = {
    "..HHH...M.", ".HHHHL.MMm", "..SSES.MMm", ".TTTT..MMm", "DTTTTSGW..", "DTttT..W..", ".BBBB..W..", ".PP.PP.W..", ".KK.KK.W..",
};
static const char* const HERO_WALK[] = {
    "..HHH...M.", ".HHHHL.MMm", "..SSES.MMm", ".TTTT..MMm", "DTTTTSGW..", "DTttT..W..", ".BBBB..W..", "..PPP..W..", "..KKK..W..",
};
static const char* const HERO_JUMP[] = {
    "..HHH...M.", ".HHHHL.MMm", "..SSES.MMm", ".TTTT..MMm", "DTTTTSGW..", "DTttT..W..", ".BBBB..W..", ".PPPP..W..", ".K..K.....",
};
static const char* const HERO_BODY[] = {  // no shovel: the swipe draws it
    "..HHH.....", ".HHHHL....", "..SSES....", ".TTTT.....", "DTTTTS....", "DTttT.....", ".BBBB.....", ".PP.PP....", ".KK.KK....",
};
static const char* const HERO_POGO[] = {
    "..HHH.....", ".HHHHL....", "..SSES....", ".TTTTT....", "DTTTGT....", "DTttT.....", ".BBBB.....",
    ".PPPP.....", "..KWK.....", "...W......", ".MMMMM....", ".MMMMm....", "..mMm.....",
};

static rgb_t hero_colour(char ch) {
  switch (ch) {
    case 'H': return rgb(255, 150, 30);
    case 'L': return rgb(255, 255, 170);
    case 'S': return rgb(255, 200, 150);
    case 'E': return rgb(40, 25, 25);
    case 'T': return rgb(40, 185, 155);
    case 't': return rgb(25, 120, 100);
    case 'D': return rgb(150, 95, 45);
    case 'B': return rgb(140, 85, 35);
    case 'P': return rgb(80, 70, 125);
    case 'K': return rgb(125, 68, 38);
    case 'W': return rgb(170, 115, 55);
    case 'G': return rgb(110, 70, 35);
    case 'M': return rgb(225, 235, 250);
    case 'm': return rgb(130, 140, 175);
    case 'N': return rgb(245, 232, 200);
    case 'n': return rgb(190, 160, 115);
    default: return rgb(0, 0, 0);
  }
}

// The swipe, in sprite columns (0 = one left of the body; mirrored when facing left): first half the shovel is
// raised high in front (wind-up), second half it's swept out flat at chest height with a bright arc behind the blade.
typedef struct {
  int8_t c, r;
  char ch;
} hero_px_t;
static const hero_px_t SWIPE_UP[] = {
    {6, 4, 'G'}, {7, 3, 'W'}, {8, 2, 'W'}, {9, 1, 'W'}, {9, 0, 'M'}, {10, 0, 'M'}, {10, -1, 'M'}, {11, -1, 'm'},
    {11, 0, 'M'}, {10, 1, 'm'},
};
static const hero_px_t SWIPE_OUT[] = {
    {6, 4, 'G'}, {7, 4, 'W'}, {8, 4, 'W'}, {9, 4, 'W'}, {10, 3, 'M'}, {10, 4, 'M'}, {10, 5, 'M'}, {11, 3, 'M'},
    {11, 4, 'M'}, {11, 5, 'm'}, {12, 4, 'M'},
};
// Two horns on the hard hat (every frame): bone, curving up and out from both sides of the hat, darker at the tips.
static const hero_px_t HORNS[] = {{1, 0, 'N'}, {0, -1, 'N'}, {0, -2, 'n'}, {5, 0, 'N'}, {6, -1, 'N'}, {6, -2, 'n'}};
static const hero_px_t SWIPE_ARC[] = {{9, -1, '*'}, {11, 0, '*'}, {12, 1, '*'}, {13, 2, '*'}, {13, 3, '*'}, {12, 6, '*'}};

static void hero_px(fb_t* fb, const digdash_t* g, int x, int y, int c, int r, rgb_t col) {
  fb_px(fb, g->facing > 0 ? x - 1 + c : x + 5 - c, y + r, col);
}

static void draw_hero(const digdash_t* g, fb_t* fb, uint32_t now) {
  if (g->state == DIGDASH_OVER) return;
  if (g->state == DIGDASH_PLAYING && (int32_t)(g->sim_t - g->invuln_until) < 0 && (now / 80) % 2) return;  // blinking
  int x = digdash_hero_sx(g), y = digdash_hero_sy(g);
  bool swiping = g->swipe > 0 && !g->pogo;
  const char* const* f = HERO_STAND;
  int h = DIGDASH_HERO_H;
  if (g->pogo) f = HERO_POGO, h = DIGDASH_POGO_H;
  else if (swiping) f = HERO_BODY;
  else if (!g->on_ground) f = HERO_JUMP;
  else if ((g->walked / 3) % 2) f = HERO_WALK;
  const hero_px_t* sw = NULL;
  int nsw = 0;
  if (swiping) {
    bool up = g->swipe > DIGDASH_SWIPE_TICKS * 3 / 4;  // a quick wind-up, then the sweep
    sw = up ? SWIPE_UP : SWIPE_OUT;
    nsw = up ? (int)(sizeof(SWIPE_UP) / sizeof(SWIPE_UP[0])) : (int)(sizeof(SWIPE_OUT) / sizeof(SWIPE_OUT[0]));
  }
  static const int8_t N[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  for (int pass = 0; pass < 2; pass++) {  // pass 0: a dark outline around the shape (reads over sky and trees); 1: colour
    for (int r = 0; r < h; r++) {
      int dy = r;  // squash (landing / a bounce): the top half drops a row onto the tunic
      if (g->squash) {
        if (r == 3) continue;
        if (r < 3) dy = r + 1;
      }
      for (int c = 0; c < 10; c++) {
        char ch = f[r][c];
        if (ch == '.') continue;
        if (pass == 0)
          for (int k = 0; k < 4; k++) hero_px(fb, g, x + N[k][0] * g->facing, y + N[k][1], c, dy, C_OUTLINE);
        else
          hero_px(fb, g, x, y, c, dy, hero_colour(ch));
      }
    }
    for (int i = 0; i < (int)(sizeof(HORNS) / sizeof(HORNS[0])); i++) {
      int hr = HORNS[i].r + (g->squash ? 1 : 0);  // they ride down with the squashed head
      if (pass == 0)
        for (int k = 0; k < 4; k++) hero_px(fb, g, x + N[k][0] * g->facing, y + N[k][1], HORNS[i].c, hr, C_OUTLINE);
      else
        hero_px(fb, g, x, y, HORNS[i].c, hr, hero_colour(HORNS[i].ch));
    }
    for (int i = 0; i < nsw; i++) {
      if (pass == 0)
        for (int k = 0; k < 4; k++) hero_px(fb, g, x + N[k][0] * g->facing, y + N[k][1], sw[i].c, sw[i].r, C_OUTLINE);
      else
        hero_px(fb, g, x, y, sw[i].c, sw[i].r, hero_colour(sw[i].ch));
    }
  }
  if (swiping && sw == SWIPE_OUT)  // the arc of the swing, fading
    for (int i = 0; i < (int)(sizeof(SWIPE_ARC) / sizeof(SWIPE_ARC[0])); i++)
      hero_px(fb, g, x, y, SWIPE_ARC[i].c, SWIPE_ARC[i].r, g->swipe > DIGDASH_SWIPE_TICKS / 4 ? rgb(255, 250, 220) : rgb(150, 170, 200));
}

static void draw_puffs(const digdash_t* g, fb_t* fb) {
  for (int i = 0; i < DIGDASH_PUFFS; i++) {
    const digdash_puff_t* p = &g->puffs[i];
    if (!p->age) continue;
    int x = p->x - (int)scroll_col(g), y = p->y;
    int r = 1 + p->age / 2;
    int pct = 100 - p->age * 9;
    rgb_t c = rgb_dim(p->c, pct);
    fb_px(fb, x - r, y, c);
    fb_px(fb, x + r, y, c);
    fb_px(fb, x - r + 1, y - 1, c);
    fb_px(fb, x + r - 1, y - 1, c);
    if (p->age < 3) fb_px(fb, x, y, rgb(255, 255, 255));
  }
}

// Score, chain and hearts on a black strip across the top (readable over the bright sky); the hero is drawn after it,
// so a high bounce shows in front of it.
static void draw_hud(const digdash_t* g, fb_t* fb, uint32_t now, bool prompt_waiting) {
  char s[16];
  fb_rect(fb, 0, 0, 64, 6, rgb(0, 0, 0));
  fb_px(fb, 2, 1, C_GOLD);  // a coin
  fb_rect(fb, 1, 2, 3, 1, C_GOLD);
  fb_px(fb, 2, 3, rgb(200, 140, 20));
  fb_px(fb, 2, 2, rgb(255, 255, 220));
  snprintf(s, sizeof(s), "%d", g->score);
  text_draw(fb, 5, 0, s, rgb(255, 225, 140));
  if (g->chain >= 2 && g->state == DIGDASH_PLAYING) {
    snprintf(s, sizeof(s), "X%d", clampi(g->chain, 2, DIGDASH_CHAIN_MAX));
    rgb_t c = g->chain >= DIGDASH_CHAIN_MAX ? ((now / 120) % 2 ? rgb(255, 255, 255) : rgb(255, 120, 60))
                                            : rgb(255, 170, 70);
    text_draw(fb, 32 - text_width(s) / 2, 0, s, c);
  }
  for (int i = 0; i < DIGDASH_LIVES; i++) {  // hearts
    int x = 47 + i * 5;
    rgb_t c = i < g->lives ? rgb(255, 60, 80) : rgb(70, 35, 50);
    fb_px(fb, x, 1, c);
    fb_px(fb, x + 2, 1, c);
    fb_rect(fb, x, 2, 3, 1, c);
    fb_px(fb, x + 1, 3, c);
  }
  if (prompt_waiting && (now / 300) % 2) {  // Claude needs you
    fb_rect(fb, 58, 0, 6, 6, rgb(0, 0, 0));
    glyph_draw(fb, 59, 0, GLYPH_BANG, rgb(255, 60, 200));
  }
}

static void box(fb_t* fb, const char* l1, rgb_t c1, const char* l3, const digdash_labels_t* lb, const char* l2) {
  int w1 = text_width(l1), w3 = l3 ? text_width(l3) : 0, w2 = l2 ? text_width(l2) + 7 : 0;
  int w = w1;
  if (w3 > w) w = w3;
  if (w2 > w) w = w2;
  w += 6;
  if (w > 64) w = 64;
  int h = 2 + 7 + (l3 ? 7 : 0) + (l2 ? 7 : 0);
  int x = (64 - w) / 2, y = 6 + (26 - h) / 2;
  fb_rect(fb, x, y, w, h, C_RULE);
  fb_rect(fb, x + 1, y + 1, w - 2, h - 2, rgb(0, 0, 0));
  int ty = y + 2;
  text_draw(fb, x + (w - w1) / 2, ty, l1, c1);
  ty += 7;
  if (l3) {
    text_draw(fb, x + (w - w3) / 2, ty, l3, rgb(255, 215, 120));
    ty += 7;
  }
  if (l2) {
    int x2 = x + (w - w2) / 2;
    btn_draw(fb, x2, ty, lb->kind, lb->layout, lb->jump_role ? lb->jump_role : BTN_CROSS, rgb(255, 170, 70));
    text_draw(fb, x2 + 7, ty, l2, rgb(255, 255, 255));
  }
}

void digdash_render(const digdash_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, digdash_labels_t labels) {
  char l1[24], l3[220];
  fb_clear(fb);
  draw_backdrop(g, fb, now);
  draw_ground(g, fb);
  draw_things(g, fb, now);
  draw_coins(g, fb, now);
  draw_hud(g, fb, now, prompt_waiting);
  draw_hero(g, fb, now);
  draw_puffs(g, fb);
  button_t jump_role = labels.jump_role ? labels.jump_role : BTN_CROSS;     // the controller's own button for jump…
  button_t swipe_role = labels.swipe_role ? labels.swipe_role : BTN_SQUARE;  // …and for the swipe
  const char* jump = padmap_button_name(labels.kind, labels.layout, jump_role);
  const char* swipe = padmap_button_name(labels.kind, labels.layout, swipe_role);
  switch (g->state) {
    case DIGDASH_TITLE: {
      snprintf(l3, sizeof(l3),
               "%s JUMP - %s SHOVEL SWIPE - DOWN IN THE AIR POINTS YOUR SHOVEL DOWN: BOUNCE ON EVERYTHING FOR GOLD - "
               "HOLD %s AS YOU LAND IT TO BOUNCE HIGHER - DON'T TOUCH THE GROUND AND THE CHAIN GROWS",
               jump, swipe, jump);
      int w = 60, h = 23, x = 2, y = 7;
      fb_rect(fb, x, y, w, h, C_RULE);
      fb_rect(fb, x + 1, y + 1, w - 2, h - 2, rgb(0, 0, 0));
      static const rgb_t H[4] = {{255, 200, 40}, {255, 150, 40}, {255, 230, 120}, {255, 170, 70}};
      const char* word = "DIGDASH";
      int tw = text_width(word);
      int tx = x + (w - tw) / 2;
      if (g->best) {
        snprintf(l1, sizeof(l1), "%d", g->best);
        tx = x + 3;
        text_draw(fb, x + w - 2 - text_width(l1), y + 2, l1, rgb(255, 215, 80));
      }
      char ch[2] = {0, 0};
      for (int i = 0; word[i]; i++) {  // the letters hop, one after another
        ch[0] = word[i];
        int hop = ((now / 90) % 14 == (uint32_t)i) ? -1 : 0;
        text_draw(fb, tx, y + 2 + hop, ch, H[(i + now / 300) % 4]);
        tx += text_width(ch) + 1;
      }
      text_ticker(fb, x + 2, y + 9, w - 4, l3, rgb(200, 170, 220), now);
      int w2 = text_width("START") + 7, x2 = x + (w - w2) / 2;
      btn_draw(fb, x2, y + 16, labels.kind, labels.layout, jump_role, rgb(255, 170, 70));
      text_draw(fb, x2 + 7, y + 16, "START", rgb(255, 255, 255));
      break;
    }
    case DIGDASH_PAUSED:
      box(fb, "PAUSED", rgb(255, 255, 255), NULL, &labels, "GO ON");
      break;
    case DIGDASH_PLAYING: break;
    case DIGDASH_OVER:
      if ((int32_t)(now - g->ended_at) < DIGDASH_GUARD_MS) break;
      if (g->new_best) snprintf(l3, sizeof(l3), "NEW BEST %d", g->score);
      else snprintf(l3, sizeof(l3), "%d - BEST %d", g->score, g->best);
      box(fb, "GAME OVER", rgb(255, 120, 90), l3, &labels, "AGAIN");
      break;
  }
}
