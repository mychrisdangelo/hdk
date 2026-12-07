// PRISM — design
//
// Hook: your ship is a small glass prism flying right through a scrolling canyon. It holds three coloured SHARDS,
//       and the mix of colours is your weapon: you SEE your firepower as the colour of your ship and its shots.
//       Shards float out of destroyed carriers and slowly cycle red → green → blue: catch one at the moment it
//       shows the colour you want.
//
// Upgrades (the prism, oldest shard falls out when a fourth is caught):
//   RED   = power   each red adds 1 damage per shot (1..4), shots get longer
//   GREEN = spread  1 green: 3-way, 2: wider 3-way, 3: 5-way fan
//   BLUE  = speed   ticks between volleys 8 → 6 → 4 → 3
//   □ (square role: □ on PlayStation, X/Y on Switch per layout) with a FULL prism = FLARE: the prism breaks into
//   light — every enemy bullet on screen vanishes and every enemy takes 6 damage. The shards are spent.
//   Losing a life loses your newest shard only (a hit stings, it doesn't wipe you out).
//
// Controls (roles, so every controller works the same; the screen draws the controller's own buttons):
//   d-pad or left stick = move (the stick is analog); hold ✕ (PlayStation) / A (Switch, confirm role) = fire
//   (holding auto-fires); □ = flare; OPTIONS / + = pause; ○ / B (back) = the PS menu (the run pauses).
//   Keyboard / API presses carry no release, so a direction press moves PRISM_PULSE_MS and a ✕ press fires
//   PRISM_FIRE_PULSE_MS.
//
// Enemies (each with its own shape and colour, read at a glance):
//   DART    orange chevron, flies straight in lines of five with a gentle wave        10 pts
//   HOOK    magenta crab, swoops in, then turns toward your row and fires once        20 pts
//   TURRET  yellow dome on the rock (floor or roof), fires aimed shots                 30 pts
//   CARRIER green pod with a colour-cycling core, slow, tough; drops a shard           50 pts
//   GUARDIAN at the end of each stage (≈ 55 s): a violet crystal whose core opens and closes; shots only hurt
//            the open core; it fires aimed bursts and fans. 500 × stage.
//
// Difficulty: each stage the canyon walls grow taller, waves come closer together, enemies fly faster and fire
//   more often, the guardian has more life. The first stage starts gentle (no walls for the first 120 columns).
// Lives: 3. Score: kills + 25 per shard caught (+100 if your prism was already full). Best kept for the session.
//
// Why it reads at 10 feet on 64x32: one 5x3 ship in the prism's own colour with a white nose, enemies of 3-4 px
//   in five distinct colours and shapes, enemy bullets drawn as bright "+" sparks (never single pixels), your
//   shots as short coloured dashes, rock as dark violet with a lit edge, and pools that cap the clutter (at most
//   14 enemy bullets, 10 enemies). The bar shows only the score, the three prism slots and your lives.
//
// Physics: fixed 25 ms steps from the clock (40 Hz), integer Q8 maths, xorshift32: same seed + same inputs = same
// run. Terrain is a 128-column ring generated just ahead of the screen; everything else lives in fixed pools.
#include "core/prism.h"

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "core/ui/btn.h"
#include "core/ui/text.h"

static const char* TAG = "prism";

#define Q 256
#define FIELD_BOT 31
#define SHIP_W 5
#define SHIP_H 3
#define SHOT_VX (3 * Q + Q / 2)
#define SHIP_X_MAX 40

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
static uint32_t isqrt32(uint32_t v) {
  uint32_t r = 0, b = 1u << 30;
  while (b > v) b >>= 2;
  while (b) {
    if (v >= r + b) {
      v -= r + b;
      r = (r >> 1) + b;
    } else {
      r >>= 1;
    }
    b >>= 2;
  }
  return r;
}
// A small sine: a = 0..255 per turn → -64..64.
static int sin64(uint32_t a) {
  static const int8_t T[17] = {0, 6, 12, 19, 24, 30, 36, 41, 45, 49, 53, 56, 59, 61, 63, 64, 64};
  a &= 255;
  int q = (int)(a & 63), v;
  if (a < 64) v = T[q * 16 / 64];
  else if (a < 128) v = T[16 - q * 16 / 64];
  else if (a < 192) v = -T[q * 16 / 64];
  else v = -T[16 - q * 16 / 64];
  return v;
}

// ---------------------------------------------------------------- shapes

typedef struct {
  uint8_t w, h;
  const char* rows[11];
} sprite_t;

static const sprite_t FOE_SPRITES[] = {
    [FOE_NONE] = {0, 0, {0}},
    [FOE_DART] = {3, 3, {".##", "##.", ".##"}},
    [FOE_HOOK] = {3, 3, {"#.#", "###", "#.#"}},
    [FOE_TURRET] = {3, 2, {".#.", "###"}},  // floor turret; a roof one is drawn flipped
    [FOE_CARRIER] = {4, 3, {".##.", "####", ".##."}},
    [FOE_GUARDIAN] = {9, 11,
                      {"....###..", "..#####..", ".######..", "#########", "#########", "#########",
                       "#########", "#########", ".######..", "..#####..", "....###.."}},
};
static const int FOE_HP[] = {0, 1, 2, 2, 4, 30};
static const int FOE_POINTS[] = {0, 10, 20, 30, 50, 500};
static const char* const FOE_NAMES[] = {"none", "dart", "hook", "turret", "carrier", "guardian"};
const char* prism_foe_name(int kind) { return kind >= 0 && kind <= FOE_GUARDIAN ? FOE_NAMES[kind] : "?"; }

// The guardian's core: local rect (left edge, the side facing you).
#define CORE_X 0
#define CORE_Y 4
#define CORE_W 3
#define CORE_H 3

static const rgb_t SHARD_RGB[4] = {{200, 200, 215}, {255, 60, 60}, {60, 255, 100}, {70, 130, 255}};

// ---------------------------------------------------------------- the prism

static int count(const prism_t* g, prism_colour_t c) {
  int n = 0;
  for (int i = 0; i < PRISM_SLOTS; i++) n += g->slots[i] == c;
  return n;
}
int prism_damage(const prism_t* g) { return 1 + count(g, SHARD_RED); }
int prism_ways(const prism_t* g) {
  int gr = count(g, SHARD_GREEN);
  return gr == 0 ? 1 : gr < 3 ? 3 : 5;
}
int prism_cooldown_ticks(const prism_t* g) {
  static const int T[4] = {8, 6, 4, 3};
  return T[count(g, SHARD_BLUE)];
}
rgb_t prism_colour(const prism_t* g) {
  int r = 0, gg = 0, b = 0, n = 0;
  for (int i = 0; i < PRISM_SLOTS; i++) {
    if (!g->slots[i]) continue;
    rgb_t c = SHARD_RGB[g->slots[i]];
    r += c.r, gg += c.g, b += c.b, n++;
  }
  if (!n) return rgb(200, 210, 230);  // clear glass
  r /= n, gg /= n, b /= n;
  int m = r > gg ? r : gg;  // full brightness: the mix, not a dim average
  if (b > m) m = b;
  if (m < 1) m = 1;
  return rgb((uint8_t)(r * 255 / m), (uint8_t)(gg * 255 / m), (uint8_t)(b * 255 / m));
}
static bool prism_full(const prism_t* g) {
  for (int i = 0; i < PRISM_SLOTS; i++)
    if (!g->slots[i]) return false;
  return true;
}
int prism_add_shard(prism_t* g, prism_colour_t c) {
  int dropped = SHARD_NONE;
  for (int i = 0; i < PRISM_SLOTS; i++)
    if (!g->slots[i]) {
      g->slots[i] = (uint8_t)c;
      return SHARD_NONE;
    }
  dropped = g->slots[0];
  memmove(&g->slots[0], &g->slots[1], PRISM_SLOTS - 1);
  g->slots[PRISM_SLOTS - 1] = (uint8_t)c;
  return dropped;
}
static void lose_newest(prism_t* g) {
  for (int i = PRISM_SLOTS - 1; i >= 0; i--)
    if (g->slots[i]) {
      g->slots[i] = SHARD_NONE;
      return;
    }
}
prism_colour_t prism_shard_colour(const prism_shard_t* s, uint32_t steps) {
  uint32_t t = (steps - s->born) * PRISM_TICK_MS / PRISM_SHARD_CYCLE_MS;
  return (prism_colour_t)(1 + t % 3);
}

// ---------------------------------------------------------------- terrain

uint32_t prism_col(const prism_t* g) { return g->scroll_q >> 8; }

static int max_wall(const prism_t* g) { return clampi(1 + g->stage, 2, 6); }

static void gen_column(prism_t* g) {
  uint32_t c = g->gen_col, i = c & (PRISM_RING - 1);
  bool calm = c < g->stage_from + 120 || g->guardian_due || g->guardian_on;  // stage start / the arena: open
  if (c % 6 == 0) {
    g->roof_d = (int8_t)rnd_range(&g->rng, -1, 1);
    g->floor_d = (int8_t)rnd_range(&g->rng, -1, 1);
  }
  int top = max_wall(g);
  if (calm) {
    if (g->roof_h > 0 && c % 2 == 0) g->roof_h--;
    if (g->floor_h > 0 && c % 2 == 0) g->floor_h--;
  } else if (c % 3 == 0) {
    g->roof_h = (int8_t)clampi(g->roof_h + g->roof_d, 0, top);
    g->floor_h = (int8_t)clampi(g->floor_h + g->floor_d, 0, top);
  }
  while (g->roof_h + g->floor_h > 10) {  // always at least 15 open rows
    if (g->roof_h > g->floor_h) g->roof_h--;
    else g->floor_h--;
  }
  g->roof[i] = (uint8_t)g->roof_h;
  g->floor_[i] = (uint8_t)g->floor_h;
  g->gen_col++;
}

static void fill(prism_t* g) {
  while (g->gen_col < prism_col(g) + 64 + 24) gen_column(g);
}

bool prism_rock(const prism_t* g, uint32_t col, int row) {
  if (row < PRISM_FIELD_Y || row > FIELD_BOT) return true;
  if (col >= g->gen_col || col + PRISM_RING <= g->gen_col) return false;
  uint32_t i = col & (PRISM_RING - 1);
  return row < PRISM_FIELD_Y + g->roof[i] || row > FIELD_BOT - g->floor_[i];
}
static bool rock_at_px(const prism_t* g, int x, int y) {
  if (x < 0 || x > 63) return false;
  return prism_rock(g, prism_col(g) + (uint32_t)x, y);
}

// ---------------------------------------------------------------- pools

static void boom(prism_t* g, int x, int y, int size, rgb_t c) {
  int slot = 0;
  for (int i = 0; i < PRISM_BOOMS; i++) {
    if (!g->booms[i].age) {
      slot = i;
      break;
    }
    if (g->booms[i].age > g->booms[slot].age) slot = i;  // full: replace the oldest
  }
  g->booms[slot] = (prism_boom_t){.x = (int16_t)x, .y = (int16_t)y, .age = 1, .size = (uint8_t)size, .c = c};
}

int prism_spawn(prism_t* g, prism_foe_kind_t kind, int x, int y) {
  for (int i = 0; i < PRISM_FOES; i++) {
    if (g->foes[i].kind) continue;
    int hp = FOE_HP[kind];
    if (kind != FOE_GUARDIAN) hp += (g->stage - 1) / 2;
    g->foes[i] = (prism_foe_t){.kind = (uint8_t)kind, .hp = (int8_t)hp, .x = x * Q, .y = y * Q};
    return i;
  }
  return -1;
}
int prism_foes_alive(const prism_t* g) {
  int n = 0;
  for (int i = 0; i < PRISM_FOES; i++) n += g->foes[i].kind != FOE_NONE;
  return n;
}

static void shoot_hot(prism_t* g, int x, int y, int vx, int vy) {
  for (int i = 0; i < PRISM_HOT; i++)
    if (!g->hot[i].used) {
      g->hot[i] = (prism_bullet_t){.x = x * Q, .y = y * Q, .vx = vx, .vy = vy, .used = true};
      return;
    }
}
static int hot_speed(const prism_t* g) { return Q * 3 / 4 + (g->stage - 1) * Q / 10; }
static void aim(prism_t* g, int x, int y, int speed, int spread_q) {
  int sx = (int)(g->x >> 8) + 2, sy = (int)(g->y >> 8) + 1;
  int dx = sx - x, dy = sy - y;
  int len = (int)isqrt32((uint32_t)(dx * dx + dy * dy));
  if (len < 1) len = 1;
  int vx = speed * dx / len, vy = speed * dy / len + spread_q;
  shoot_hot(g, x, y, vx, vy);
}

// ---------------------------------------------------------------- runs

void prism_reset(prism_t* g, uint32_t seed) {
  int best = g->best;
  memset(g, 0, sizeof(*g));
  g->best = best;
  g->seed = seed ? seed : 1;
  g->rng = g->seed;
  g->state = PRISM_TITLE;
  g->stage = 1;
  g->lives = PRISM_LIVES;
  g->x = 6 * Q;
  g->y = (PRISM_FIELD_Y + PRISM_FIELD_H / 2 - 1) * Q;
  g->next_wave = 40;
  g->guardian_slot = -1;
  fill(g);
  LOG_I(TAG, "new run (seed 0x%08x, best %d)", (unsigned)g->seed, g->best);
}

static void start(prism_t* g, uint32_t now) {
  g->state = PRISM_PLAYING;
  g->sim_t = now;
  g->stage_at = 0;
  LOG_I(TAG, "start: stage %d, %d lives", g->stage, g->lives);
}

void prism_pause(prism_t* g) {
  if (g->state != PRISM_PLAYING) return;
  g->state = PRISM_PAUSED;
  LOG_I(TAG, "paused (stage %d, column %u, score %d)", g->stage, (unsigned)prism_col(g), g->score);
}
bool prism_running(const prism_t* g) { return g->state == PRISM_PLAYING; }

static void flare(prism_t* g, uint32_t now) {
  if (!prism_full(g)) {
    LOG_I(TAG, "flare refused: the prism isn't full");
    return;
  }
  g->flare_c = prism_colour(g);
  memset(g->slots, 0, sizeof(g->slots));
  int cleared = 0, killed = 0;
  for (int i = 0; i < PRISM_HOT; i++) cleared += g->hot[i].used, g->hot[i].used = false;
  for (int i = 0; i < PRISM_FOES; i++) {
    prism_foe_t* f = &g->foes[i];
    if (!f->kind) continue;
    f->hp -= 6;
    f->flash = 4;
    if (f->hp <= 0 && f->kind != FOE_GUARDIAN) killed++;
  }
  g->flare_at = now | 1;
  LOG_I(TAG, "FLARE: %d enemy bullets cleared, %d enemies hit hard", cleared, killed);
}

bool prism_press(prism_t* g, button_t b, uint32_t now) {
  switch (g->state) {
    case PRISM_TITLE:
      if (b == BTN_CROSS) {
        start(g, now);
        g->fire_until = 0;  // the start press doesn't also fire
        return true;
      }
      return false;
    case PRISM_PAUSED:
      if (b == BTN_OPTIONS || b == BTN_CROSS) {
        g->state = PRISM_PLAYING;
        g->sim_t = now;
        LOG_I(TAG, "resumed");
        return true;
      }
      return false;
    case PRISM_OVER:
      if (b == BTN_CROSS && (int32_t)(now - g->ended_at) >= PRISM_GUARD_MS) {
        prism_reset(g, g->rng ^ now);
        start(g, now);
        return true;
      }
      return false;
    case PRISM_PLAYING:
      if (b == BTN_OPTIONS) {
        prism_pause(g);
        return true;
      }
      if (b == BTN_CROSS) {
        g->fire_until = now + PRISM_FIRE_PULSE_MS;
        return true;
      }
      if (b == BTN_SQUARE) {
        uint32_t before = g->flare_at;
        flare(g, now);
        (void)before;
        return true;
      }
      for (int d = 0; d < 4; d++) {
        static const button_t DIRS[4] = {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT};
        if (b == DIRS[d]) {
          g->pulse_until[d] = now + PRISM_PULSE_MS;
          return true;
        }
      }
      return false;
  }
  return false;
}

void prism_set_held(prism_t* g, uint32_t held_roles, int lx, int ly, uint32_t now) {
  (void)now;
  g->held = held_roles;
  g->lx = (int16_t)lx;
  g->ly = (int16_t)ly;
}

// ---------------------------------------------------------------- one step

static void hurt(prism_t* g, uint32_t t, int* ev) {
  if ((int32_t)(t - g->invuln_until) < 0) return;
  int sx = (int)(g->x >> 8), sy = (int)(g->y >> 8);
  boom(g, sx + 2, sy + 1, 6, rgb(255, 200, 120));
  g->lives--;
  lose_newest(g);
  *ev |= PRISM_EV_HURT;
  for (int i = 0; i < PRISM_HOT; i++) g->hot[i].used = false;  // a breath after a hit
  if (g->lives <= 0) {
    g->state = PRISM_OVER;
    g->ended_at = t;
    g->new_best = g->score > g->best;
    if (g->new_best) g->best = g->score;
    *ev |= PRISM_EV_OVER;
    LOG_I(TAG, "game over: score %d (stage %d, column %u)%s", g->score, g->stage, (unsigned)prism_col(g),
          g->new_best ? " NEW BEST" : "");
    return;
  }
  g->invuln_until = t + PRISM_INVULN_MS;
  LOG_I(TAG, "hit: %d lives left, prism now %d/%d/%d (r/g/b)", g->lives, count(g, SHARD_RED), count(g, SHARD_GREEN),
        count(g, SHARD_BLUE));
}

static void move_ship(prism_t* g, uint32_t t) {
  int dx = 0, dy = 0;  // Q8 per tick
  int sp = PRISM_SHIP_SPEED;
  bool up = (g->held & BTN_UP) || (int32_t)(t - g->pulse_until[0]) < 0;
  bool down = (g->held & BTN_DOWN) || (int32_t)(t - g->pulse_until[1]) < 0;
  bool left = (g->held & BTN_LEFT) || (int32_t)(t - g->pulse_until[2]) < 0;
  bool right = (g->held & BTN_RIGHT) || (int32_t)(t - g->pulse_until[3]) < 0;
  if (up) dy -= sp;
  if (down) dy += sp;
  if (left) dx -= sp;
  if (right) dx += sp;
  if (!dx && iabs(g->lx) > 120) dx = sp * clampi(g->lx, -PAD_AXIS_MAX, PAD_AXIS_MAX) / PAD_AXIS_MAX;
  if (!dy && iabs(g->ly) > 120) dy = sp * clampi(g->ly, -PAD_AXIS_MAX, PAD_AXIS_MAX) / PAD_AXIS_MAX;
  g->x = clampi(g->x + dx, 0, SHIP_X_MAX * Q);
  g->y = clampi(g->y + dy, PRISM_FIELD_Y * Q, (FIELD_BOT - SHIP_H + 1) * Q);
}

static void fire(prism_t* g, uint32_t t) {
  if (g->cooldown) {
    g->cooldown--;
    return;
  }
  bool trigger = (g->held & BTN_CROSS) || (int32_t)(t - g->fire_until) < 0;
  if (!trigger) return;
  static const int16_t SPREAD[3][5] = {{0}, {0, 90, -90}, {0, 90, -90, 230, -230}};
  int ways = prism_ways(g), gr = count(g, SHARD_GREEN);
  const int16_t* vys = ways == 1 ? SPREAD[0] : ways == 3 ? SPREAD[1] : SPREAD[2];
  int wide = gr == 2 ? 2 : 1;  // two greens: the same 3-way, twice as wide
  int fired = 0;
  for (int w = 0; w < ways; w++) {
    for (int i = 0; i < PRISM_SHOTS; i++) {
      if (g->shots[i].used) continue;
      g->shots[i] = (prism_bullet_t){.x = g->x + SHIP_W * Q, .y = g->y + Q, .vx = SHOT_VX, .vy = vys[w] * wide,
                                     .power = (uint8_t)prism_damage(g), .used = true};
      fired++;
      break;
    }
  }
  if (fired) g->cooldown = (uint16_t)(prism_cooldown_ticks(g) - 1);
}

static void kill(prism_t* g, int i, int* ev, uint32_t t) {
  prism_foe_t* f = &g->foes[i];
  const sprite_t* s = &FOE_SPRITES[f->kind];
  int cx = (int)(f->x >> 8) + s->w / 2, cy = (int)(f->y >> 8) + s->h / 2;
  static const rgb_t C[] = {{0, 0, 0}, {255, 150, 60}, {255, 80, 220}, {255, 220, 60}, {80, 255, 140}, {190, 120, 255}};
  g->score += FOE_POINTS[f->kind] * (f->kind == FOE_GUARDIAN ? g->stage : 1);
  *ev |= PRISM_EV_KILL;
  if (f->kind == FOE_GUARDIAN) {
    boom(g, cx, cy, 12, rgb(230, 200, 255));
    boom(g, cx - 3, cy - 3, 8, rgb(255, 255, 255));
    boom(g, cx + 2, cy + 3, 8, rgb(190, 120, 255));
    *ev |= PRISM_EV_CLEAR;
    LOG_I(TAG, "guardian %d down: +%d (score %d) → stage %d", g->stage, FOE_POINTS[FOE_GUARDIAN] * g->stage, g->score,
          g->stage + 1);
    g->guardian_on = g->guardian_due = false;
    g->guardian_slot = -1;
    g->stage++;
    g->stage_from = prism_col(g) + 64;  // terrain generated from here on is the new stage's
    g->stage_at = g->steps;
    g->clear_at = t | 1;
    g->next_wave = prism_col(g) + 90;
    g->waves = 0;
  } else {
    boom(g, cx, cy, 4, C[f->kind]);
    if (f->carries) {
      for (int k = 0; k < PRISM_SHARDS; k++)
        if (!g->shards[k].used) {
          g->shards[k] = (prism_shard_t){.x = cx * Q, .y = cy * Q, .born = g->steps, .used = true};
          LOG_I(TAG, "a shard floats out (carrier at %d,%d)", cx, cy);
          break;
        }
    }
  }
  f->kind = FOE_NONE;
}

static bool overlap(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
  return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

static void spawn_waves(prism_t* g, uint32_t t, int* ev) {
  uint32_t col = prism_col(g);
  if (!g->guardian_due && !g->guardian_on && col >= g->stage_from + PRISM_STAGE_LEN) {
    g->guardian_due = true;
    g->wave_left = 0;
    LOG_I(TAG, "stage %d: the guardian approaches (column %u)", g->stage, (unsigned)col);
  }
  if (g->guardian_due && !g->guardian_on) {
    if (prism_foes_alive(g)) return;  // the stragglers first
    int slot = prism_spawn(g, FOE_GUARDIAN, 66, PRISM_FIELD_Y + (PRISM_FIELD_H - 11) / 2);
    if (slot < 0) return;
    g->foes[slot].hp = (int8_t)clampi(30 + 15 * (g->stage - 1), 1, 120);
    g->guardian_hp_max = g->foes[slot].hp;
    g->foes[slot].vx = -Q / 2;
    g->guardian_on = true;
    g->guardian_slot = slot;
    *ev |= PRISM_EV_GUARDIAN;
    LOG_I(TAG, "guardian %d arrives (%d hp)", g->stage, g->guardian_hp_max);
    return;
  }
  if (g->guardian_due) return;
  // the wave being spawned
  if (g->wave_left) {
    if (g->wave_timer) {
      g->wave_timer--;
      return;
    }
    int k = g->wave_kind, y = g->wave_row;
    if (k == FOE_HOOK) y = (g->wave_left % 2) ? PRISM_FIELD_Y + 2 : FIELD_BOT - 4;
    int slot = prism_spawn(g, (prism_foe_kind_t)k, 66, y);
    if (slot >= 0) {
      prism_foe_t* f = &g->foes[slot];
      int speed = Q * (k == FOE_CARRIER ? 1 : 3) / 4 + (g->stage - 1) * Q / 8;
      f->vx = -speed;
      f->phase = (uint16_t)(g->wave_left * 40);
      f->carries = g->wave_carrier == g->wave_left;
    }
    g->wave_left--;
    g->wave_timer = g->wave_gap;
    return;
  }
  if (col < g->next_wave) return;
  // a new wave
  g->waves++;
  int roll = rnd_range(&g->rng, 0, 99);
  int kind = roll < 40 ? FOE_DART : roll < 65 ? FOE_HOOK : roll < 85 ? FOE_TURRET : FOE_CARRIER;
  if (g->waves % 4 == 3) kind = FOE_CARRIER;  // a shard at least every four waves
  int gap = clampi(95 - 12 * (g->stage - 1), 45, 95);
  g->next_wave = col + (uint32_t)rnd_range(&g->rng, gap - 15, gap + 15);
  g->wave_kind = (uint8_t)kind;
  g->wave_carrier = 0xff;
  switch (kind) {
    case FOE_DART:
      g->wave_left = 5;
      g->wave_gap = 9;
      g->wave_row = (int16_t)rnd_range(&g->rng, PRISM_FIELD_Y + 5, FIELD_BOT - 7);
      if (rnd_range(&g->rng, 0, 3) == 0) g->wave_carrier = 1;  // sometimes the last dart carries a shard
      break;
    case FOE_HOOK:
      g->wave_left = 3;
      g->wave_gap = 22;
      break;
    case FOE_CARRIER:
      g->wave_left = 1;
      g->wave_gap = 0;
      g->wave_row = (int16_t)rnd_range(&g->rng, PRISM_FIELD_Y + 6, FIELD_BOT - 8);
      g->wave_carrier = 1;
      break;
    case FOE_TURRET: {
      g->wave_left = 0;  // placed on the rock now, one or two
      int n = g->stage > 1 ? 2 : 1;
      for (int k = 0; k < n; k++) {
        int x = 64 + 2 + k * 18;
        uint32_t c = col + (uint32_t)x;
        bool roof = rnd_range(&g->rng, 0, 1) == 1;
        int h = 0;
        for (int dx = 0; dx < 3; dx++) {
          uint32_t i = (c + (uint32_t)dx) & (PRISM_RING - 1);
          int hh = roof ? g->roof[i] : g->floor_[i];
          if (hh > h) h = hh;
        }
        int y = roof ? PRISM_FIELD_Y + h : FIELD_BOT - h - 1;
        int slot = prism_spawn(g, FOE_TURRET, x, y);
        if (slot >= 0) {
          g->foes[slot].ceiling = roof;
          g->foes[slot].vx = -PRISM_SCROLL;  // sits on the rock: moves with it
          g->foes[slot].phase = (uint16_t)rnd_range(&g->rng, 10, 40);
        }
      }
      break;
    }
    default: break;
  }
  (void)t;
  LOG_D(TAG, "wave %d: %s", g->waves, prism_foe_name(kind));
}

static void update_foes(prism_t* g, uint32_t t, int* ev) {
  int sx = (int)(g->x >> 8), sy = (int)(g->y >> 8);
  for (int i = 0; i < PRISM_FOES; i++) {
    prism_foe_t* f = &g->foes[i];
    if (!f->kind) continue;
    f->age++;
    if (f->flash) f->flash--;
    int fx = (int)(f->x >> 8), fy = (int)(f->y >> 8);
    const sprite_t* s = &FOE_SPRITES[f->kind];
    int fire_every = clampi(80 - 12 * (g->stage - 1), 35, 80);
    switch (f->kind) {
      case FOE_DART:
        f->x += f->vx;
        f->y += sin64(f->age * 4 + f->phase) * Q / 160;
        if (g->stage > 1 && f->age % 90 == 45 && fx < 60 && fx > sx + 10) aim(g, fx, fy + 1, hot_speed(g), 0);
        break;
      case FOE_HOOK:
        f->x += f->vx;
        if (fx < 46) {  // the swoop: turn toward your row
          int want = (sy - fy) * Q / 8;
          f->vy = clampi(want, -Q / 2, Q / 2);
          if (!f->phase) {
            f->phase = 1;
            aim(g, fx, fy + 1, hot_speed(g), 0);
          }
        }
        f->y += f->vy;
        break;
      case FOE_TURRET:
        f->x += f->vx;
        if (fx < 60 && fx > 2 && ++f->phase % (uint16_t)fire_every == 0) aim(g, fx + 1, f->ceiling ? fy + 2 : fy - 1, hot_speed(g), 0);
        break;
      case FOE_CARRIER:
        f->x += f->vx;
        f->y += sin64(f->age * 3) * Q / 200;
        break;
      case FOE_GUARDIAN: {
        if (f->x > 50 * Q) f->x += f->vx;  // enter, then hold
        int mid = PRISM_FIELD_Y + (PRISM_FIELD_H - 11) / 2;
        f->y = (mid + sin64(f->age * 2) * 6 / 64) * Q;
        int every = clampi(55 - 6 * (g->stage - 1), 30, 55);
        if (f->hp * 2 < g->guardian_hp_max) every = every * 2 / 3;  // angrier when hurt
        if (f->x <= 50 * Q && f->age % (uint32_t)every == 0) {
          if ((f->age / (uint32_t)every) % 2) {  // aimed burst of three
            for (int k = -1; k <= 1; k++) aim(g, fx, fy + 5, hot_speed(g), k * Q / 5);
          } else {  // a fan to the left
            for (int k = -2; k <= 2; k++) shoot_hot(g, fx, fy + 5, -hot_speed(g), k * Q / 4);
          }
        }
        break;
      }
      default: break;
    }
    fx = (int)(f->x >> 8), fy = (int)(f->y >> 8);
    if (fx < -s->w - 2 || fy < PRISM_FIELD_Y - 8 || fy > FIELD_BOT + 8) {
      f->kind = FOE_NONE;  // gone off screen
      continue;
    }
    if (f->hp <= 0) {
      kill(g, i, ev, t);
      continue;
    }
    // touching you
    if (g->state == PRISM_PLAYING && overlap(sx + 1, sy + 1, 3, 1, fx, fy, s->w, s->h)) {
      hurt(g, t, ev);
      if (f->kind != FOE_GUARDIAN) {
        f->hp -= 3;
        if (f->hp <= 0) kill(g, i, ev, t);
      }
    }
  }
}

static bool guardian_core_open(const prism_foe_t* f) { return f->x <= 52 * Q && (f->age % 120) >= 40 && (f->age % 120) < 100; }

static void update_shots(prism_t* g, uint32_t t, int* ev) {
  for (int i = 0; i < PRISM_SHOTS; i++) {
    prism_bullet_t* b = &g->shots[i];
    if (!b->used) continue;
    b->x += b->vx;
    b->y += b->vy;
    int bx = (int)(b->x >> 8), by = (int)(b->y >> 8);
    if (bx > 64 || by < PRISM_FIELD_Y || by > FIELD_BOT || rock_at_px(g, bx, by)) {
      b->used = false;
      continue;
    }
    for (int k = 0; k < PRISM_FOES && b->used; k++) {
      prism_foe_t* f = &g->foes[k];
      if (!f->kind) continue;
      const sprite_t* s = &FOE_SPRITES[f->kind];
      int fx = (int)(f->x >> 8), fy = (int)(f->y >> 8);
      if (!overlap(bx - 1, by, 2, 1, fx, fy, s->w, s->h)) continue;
      b->used = false;
      if (f->kind == FOE_GUARDIAN) {
        bool core = guardian_core_open(f) && overlap(bx - 1, by, 2, 1, fx + CORE_X, fy + CORE_Y, CORE_W, CORE_H);
        if (!core) {
          boom(g, bx, by, 1, rgb(120, 110, 160));  // a spark off the armour
          continue;
        }
      }
      f->hp -= b->power;
      f->flash = 2;
      if (f->hp <= 0) kill(g, k, ev, t);
    }
  }
}

static void update_hot(prism_t* g, uint32_t t, int* ev) {
  int sx = (int)(g->x >> 8), sy = (int)(g->y >> 8);
  for (int i = 0; i < PRISM_HOT; i++) {
    prism_bullet_t* b = &g->hot[i];
    if (!b->used) continue;
    b->x += b->vx;
    b->y += b->vy;
    int bx = (int)(b->x >> 8), by = (int)(b->y >> 8);
    if (bx < -2 || bx > 66 || by < PRISM_FIELD_Y || by > FIELD_BOT || rock_at_px(g, bx, by)) {
      b->used = false;
      continue;
    }
    if (g->state == PRISM_PLAYING && overlap(sx + 1, sy + 1, 3, 1, bx, by, 1, 1)) {
      b->used = false;
      hurt(g, t, ev);
    }
  }
}

static void update_shards(prism_t* g, int* ev) {
  int sx = (int)(g->x >> 8), sy = (int)(g->y >> 8);
  for (int i = 0; i < PRISM_SHARDS; i++) {
    prism_shard_t* s = &g->shards[i];
    if (!s->used) continue;
    s->x -= PRISM_SCROLL;
    s->y += sin64((g->steps - s->born) * 6) * Q / 256;
    int x = (int)(s->x >> 8), y = (int)(s->y >> 8);
    if (x < -2) {
      s->used = false;
      continue;
    }
    if (overlap(sx - 1, sy - 1, SHIP_W + 2, SHIP_H + 2, x - 1, y - 1, 2, 2)) {
      prism_colour_t c = prism_shard_colour(s, g->steps);
      bool was_full = prism_full(g);
      int dropped = prism_add_shard(g, c);
      g->score += was_full ? 100 : 25;
      s->used = false;
      *ev |= PRISM_EV_SHARD;
      static const char* const N[4] = {"-", "RED", "GREEN", "BLUE"};
      LOG_I(TAG, "caught a %s shard%s%s → damage %d, %d-way, every %d ticks", N[c], dropped ? ", dropped a " : "",
            dropped ? N[dropped] : "", prism_damage(g), prism_ways(g), prism_cooldown_ticks(g));
    }
  }
}

static void step(prism_t* g, uint32_t t, int* ev) {
  g->steps++;
  g->scroll_q += PRISM_SCROLL;
  fill(g);
  move_ship(g, t);
  int sx = (int)(g->x >> 8), sy = (int)(g->y >> 8);
  for (int dx = 0; dx < SHIP_W; dx++)  // the rock: the ship's middle row (forgiving on the fins)
    if (rock_at_px(g, sx + dx, sy + 1)) {
      hurt(g, t, ev);
      if (g->state != PRISM_PLAYING) return;
      g->y = (PRISM_FIELD_Y + PRISM_FIELD_H / 2 - 1) * Q;  // put back in the open
      break;
    }
  fire(g, t);
  spawn_waves(g, t, ev);
  update_foes(g, t, ev);
  if (g->state != PRISM_PLAYING) return;
  update_shots(g, t, ev);
  update_hot(g, t, ev);
  if (g->state != PRISM_PLAYING) return;
  update_shards(g, ev);
  for (int i = 0; i < PRISM_BOOMS; i++)
    if (g->booms[i].age && ++g->booms[i].age > 14) g->booms[i].age = 0;
}

int prism_tick(prism_t* g, uint32_t now) {
  int ev = 0;
  if (g->state == PRISM_OVER) {  // let the explosions finish
    for (; (int32_t)(now - g->sim_t) >= PRISM_TICK_MS; g->sim_t += PRISM_TICK_MS)
      for (int i = 0; i < PRISM_BOOMS; i++)
        if (g->booms[i].age && ++g->booms[i].age > 14) g->booms[i].age = 0;
    return 0;
  }
  if (g->state != PRISM_PLAYING) return 0;
  if (g->steps == 0) ev |= PRISM_EV_START;
  if ((int32_t)(now - g->sim_t) > 500) g->sim_t = now - 500;  // a long stall: don't fast-forward forever
  while ((int32_t)(now - g->sim_t) >= PRISM_TICK_MS && g->state == PRISM_PLAYING) {
    g->sim_t += PRISM_TICK_MS;
    step(g, g->sim_t, &ev);
  }
  if (g->state == PRISM_OVER) g->sim_t = now;
  if (ev & PRISM_EV_FLARE) LOG_D(TAG, "flare");
  return ev | (g->flare_at && (int32_t)(now - g->flare_at) < PRISM_TICK_MS ? PRISM_EV_FLARE : 0);
}

// ---------------------------------------------------------------- drawing

static const rgb_t C_BAR = {12, 8, 26}, C_RULE = {50, 36, 90};
static rgb_t scale(rgb_t c, int pct) {
  pct = clampi(pct, 0, 100);
  return rgb((uint8_t)(c.r * pct / 100), (uint8_t)(c.g * pct / 100), (uint8_t)(c.b * pct / 100));
}

static void sprite(fb_t* fb, const sprite_t* s, int x, int y, rgb_t c, bool flip) {
  for (int r = 0; r < s->h; r++) {
    const char* row = s->rows[flip ? s->h - 1 - r : r];
    for (int k = 0; k < s->w; k++)
      if (row[k] == '#') fb_px(fb, x + k, y + r, c);
  }
}

static void draw_stars(const prism_t* g, fb_t* fb) {
  for (int i = 0; i < 18; i++) {
    uint32_t h = (uint32_t)i * 2654435761u;
    int layer = i % 3;  // three depths: far stars drift slowest
    int span = 64 + 16;
    int x = (int)((h >> 8) % (uint32_t)span) - (int)((g->scroll_q >> 8) * (uint32_t)(layer + 1) / 4 % (uint32_t)span);
    if (x < 0) x += span;
    int y = PRISM_FIELD_Y + (int)((h >> 20) % PRISM_FIELD_H);
    static const rgb_t C[3] = {{30, 30, 55}, {55, 55, 90}, {95, 95, 140}};
    fb_px(fb, x, y, C[layer]);
  }
}

static void draw_rock(const prism_t* g, fb_t* fb) {
  uint32_t col = prism_col(g);
  for (int x = 0; x < 64; x++) {
    uint32_t i = (col + (uint32_t)x) & (PRISM_RING - 1);
    int r = g->roof[i], f = g->floor_[i];
    for (int y = 0; y < r; y++) fb_px(fb, x, PRISM_FIELD_Y + y, y == r - 1 ? rgb(130, 95, 200) : rgb(42, 28, 72));
    for (int y = 0; y < f; y++) fb_px(fb, x, FIELD_BOT - y, y == f - 1 ? rgb(130, 95, 200) : rgb(42, 28, 72));
  }
}

static void draw_foes(const prism_t* g, fb_t* fb, uint32_t now) {
  static const rgb_t C[] = {{0, 0, 0}, {255, 140, 50}, {255, 70, 210}, {255, 215, 50}, {70, 235, 120}, {170, 110, 255}};
  for (int i = 0; i < PRISM_FOES; i++) {
    const prism_foe_t* f = &g->foes[i];
    if (!f->kind) continue;
    int x = (int)(f->x >> 8), y = (int)(f->y >> 8);
    rgb_t c = f->flash ? rgb(255, 255, 255) : C[f->kind];
    const sprite_t* s = &FOE_SPRITES[f->kind];
    if (f->kind == FOE_GUARDIAN) {
      sprite(fb, s, x, y, f->flash ? rgb(230, 220, 255) : rgb(90, 55, 150), false);
      for (int r = 1; r < s->h - 1; r++) fb_px(fb, x + 4 + (r % 3), y + r, rgb(150, 110, 230));  // facets
      bool open = guardian_core_open(f);
      rgb_t core = open ? ((now / 120) % 2 ? rgb(255, 255, 255) : rgb(255, 90, 140)) : rgb(60, 50, 80);
      fb_rect(fb, x + CORE_X, y + CORE_Y, CORE_W, CORE_H, core);
      if (!open) fb_rect(fb, x + CORE_X, y + CORE_Y + 1, CORE_W, 1, rgb(120, 100, 160));  // the shutter seam
      continue;
    }
    sprite(fb, s, x, y, c, f->kind == FOE_TURRET && f->ceiling);
    if (f->kind == FOE_CARRIER && !f->flash) {  // its core cycles like the shard inside
      uint32_t ph = (now / PRISM_SHARD_CYCLE_MS) % 3;
      fb_px(fb, x + 1, y + 1, SHARD_RGB[1 + ph]);
      fb_px(fb, x + 2, y + 1, SHARD_RGB[1 + ph]);
    } else if (f->carries && f->kind == FOE_DART && !f->flash && (now / 200) % 2) {
      fb_px(fb, x + 2, y + 1, rgb(255, 255, 255));
    }
  }
}

static void draw_ship(const prism_t* g, fb_t* fb, uint32_t now) {
  if (g->state == PRISM_OVER) return;
  if (g->state == PRISM_PLAYING && (int32_t)(g->sim_t - g->invuln_until) < 0 && (now / 100) % 2) return;  // blinking
  int x = (int)(g->x >> 8), y = (int)(g->y >> 8);
  rgb_t c = prism_colour(g);
  // a glass wedge: tall at the back, a white-hot nose
  fb_px(fb, x, y, c);
  fb_px(fb, x + 1, y, c);
  for (int k = 0; k < 4; k++) fb_px(fb, x + k, y + 1, c);
  fb_px(fb, x + 4, y + 1, rgb(255, 255, 255));
  fb_px(fb, x, y + 2, c);
  fb_px(fb, x + 1, y + 2, c);
  if (g->state == PRISM_PLAYING) fb_px(fb, x - 1, y + 1, (now / 60) % 2 ? rgb(255, 160, 60) : rgb(160, 60, 20));  // exhaust
}

static void draw_shots(const prism_t* g, fb_t* fb) {
  rgb_t c = prism_colour(g);
  int len = 1 + count(g, SHARD_RED);  // longer dashes = more power
  if (len > 3) len = 3;
  for (int i = 0; i < PRISM_SHOTS; i++) {
    const prism_bullet_t* b = &g->shots[i];
    if (!b->used) continue;
    int x = (int)(b->x >> 8), y = (int)(b->y >> 8);
    for (int k = 0; k < len; k++) fb_px(fb, x - k, y, k ? scale(c, 70) : rgb(255, 255, 255));
  }
  for (int i = 0; i < PRISM_HOT; i++) {  // enemy bullets: a "+" spark, never a lone pixel
    const prism_bullet_t* b = &g->hot[i];
    if (!b->used) continue;
    int x = (int)(b->x >> 8), y = (int)(b->y >> 8);
    rgb_t arm = rgb(150, 20, 70);
    fb_px(fb, x - 1, y, arm);
    fb_px(fb, x + 1, y, arm);
    fb_px(fb, x, y - 1, arm);
    fb_px(fb, x, y + 1, arm);
    fb_px(fb, x, y, rgb(255, 90, 150));
  }
}

static void draw_shards(const prism_t* g, fb_t* fb, uint32_t now) {
  for (int i = 0; i < PRISM_SHARDS; i++) {
    const prism_shard_t* s = &g->shards[i];
    if (!s->used) continue;
    int x = (int)(s->x >> 8), y = (int)(s->y >> 8);
    rgb_t c = SHARD_RGB[prism_shard_colour(s, g->steps)];
    fb_rect(fb, x - 1, y - 1, 2, 2, c);
    if ((now / 150) % 2) fb_px(fb, x - 1, y - 1, rgb(255, 255, 255));  // twinkle
  }
}

static void draw_booms(const prism_t* g, fb_t* fb) {
  for (int i = 0; i < PRISM_BOOMS; i++) {
    const prism_boom_t* b = &g->booms[i];
    if (!b->age) continue;
    int r = 1 + b->age * b->size / 10;
    int pct = 100 - b->age * 7;
    static const int8_t D[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, -1}, {1, -1}, {-1, 1}};
    for (int k = 0; k < 8; k++) {
      int rr = k < 4 ? r : r * 3 / 4;
      fb_px(fb, b->x + D[k][0] * rr, b->y + D[k][1] * rr, scale(b->c, pct));
    }
    if (b->age < 4) fb_px(fb, b->x, b->y, rgb(255, 255, 255));
  }
}

static void draw_bar(const prism_t* g, fb_t* fb, uint32_t now, bool prompt_waiting) {
  char s[16];
  fb_rect(fb, 0, 0, 64, 6, C_BAR);
  fb_rect(fb, 0, 6, 64, 1, C_RULE);
  snprintf(s, sizeof(s), "%d", g->score);
  text_draw(fb, 1, 0, s, rgb(255, 225, 140));
  // the prism: three slots
  for (int i = 0; i < PRISM_SLOTS; i++) {
    int x = 31 + i * 5;
    if (g->slots[i]) fb_rect(fb, x, 1, 4, 4, SHARD_RGB[g->slots[i]]);
    else {
      fb_rect(fb, x, 1, 4, 4, rgb(55, 45, 85));
      fb_rect(fb, x + 1, 2, 2, 2, C_BAR);
    }
  }
  if (prism_full(g) && g->state == PRISM_PLAYING && (now / 250) % 2) fb_rect(fb, 30, 0, 16, 1, rgb(255, 255, 255));  // flare ready
  // lives: little wedges
  for (int i = 0; i < g->lives && i < 3; i++) {
    int x = 48 + i * 4;
    fb_px(fb, x, 2, rgb(200, 210, 230));
    fb_px(fb, x + 1, 2, rgb(255, 255, 255));
    fb_px(fb, x, 1, rgb(200, 210, 230));
    fb_px(fb, x, 3, rgb(200, 210, 230));
  }
  if (prompt_waiting && (now / 300) % 2) {  // Claude needs you
    fb_rect(fb, 59, 0, 5, 6, C_BAR);
    glyph_draw(fb, 59, 0, GLYPH_BANG, rgb(255, 60, 200));
  }
}

// A framed box in the middle of the field: line 1, an optional ticker line, an optional button + line.
static void box(fb_t* fb, uint32_t now, const char* l1, rgb_t c1, const char* l3, bool tick3, const prism_labels_t* lb,
                button_t role, const char* l2) {
  int w1 = text_width(l1), w3 = l3 ? text_width(l3) : 0, w2 = l2 ? text_width(l2) + 7 : 0;
  int w = w1;
  if (!tick3 && w3 > w) w = w3;
  if (w2 > w) w = w2;
  w += 6;
  if (tick3) w = 60;
  if (w > 64) w = 64;
  int h = 2 + 7 + (l3 ? 7 : 0) + (l2 ? 7 : 0);
  int x = (64 - w) / 2, y = PRISM_FIELD_Y + (PRISM_FIELD_H - h) / 2;
  fb_rect(fb, x, y, w, h, C_RULE);
  fb_rect(fb, x + 1, y + 1, w - 2, h - 2, rgb(0, 0, 0));
  int ty = y + 2;
  text_draw(fb, x + (w - w1) / 2, ty, l1, c1);
  ty += 7;
  if (l3) {
    if (tick3) text_ticker(fb, x + 2, ty, w - 4, l3, rgb(170, 160, 220), now);
    else text_draw(fb, x + (w - w3) / 2, ty, l3, rgb(170, 160, 220));
    ty += 7;
  }
  if (l2) {
    int x2 = x + (w - w2) / 2;
    btn_draw(fb, x2, ty, lb->kind, lb->layout, role, rgb(150, 140, 255));
    text_draw(fb, x2 + 7, ty, l2, rgb(255, 255, 255));
  }
}

static void draw_title_word(fb_t* fb, int x, int y, uint32_t now) {
  // PRISM, each letter its own hue, the colours walking along
  static const rgb_t H[6] = {{255, 70, 70}, {255, 170, 50}, {240, 240, 70}, {70, 240, 110}, {70, 150, 255}, {190, 90, 255}};
  const char* word = "PRISM";
  char ch[2] = {0, 0};
  for (int i = 0; word[i]; i++) {
    ch[0] = word[i];
    text_draw(fb, x, y, ch, H[(i + now / 300) % 6]);
    x += text_width(ch) + 1;
  }
}

void prism_render(const prism_t* g, fb_t* fb, uint32_t now, bool prompt_waiting, prism_labels_t labels) {
  char l1[24], l3[160];  // the title help line is ~130 characters
  fb_clear(fb);
  draw_stars(g, fb);
  draw_rock(g, fb);
  draw_shards(g, fb, now);
  draw_foes(g, fb, now);
  draw_shots(g, fb);
  draw_ship(g, fb, now);
  draw_booms(g, fb);
  if (g->flare_at && (int32_t)(now - g->flare_at) < 400) {  // the flare: the field washes white, fading
    int pct = 80 - (int)(now - g->flare_at) * 80 / 400;
    for (int y = PRISM_FIELD_Y; y < 32; y++)
      for (int x = 0; x < 64; x++) {
        rgb_t c = fb_get(fb, x, y);
        int a = pct * 255 / 100;
        rgb_t w = g->flare_c;
        fb_px(fb, x, y, rgb((uint8_t)(c.r + (w.r - c.r) * a / 255), (uint8_t)(c.g + (w.g - c.g) * a / 255),
                            (uint8_t)(c.b + (w.b - c.b) * a / 255)));
      }
  }
  draw_bar(g, fb, now, prompt_waiting);
  const char* fire_name = padmap_button_name(labels.kind, labels.layout, BTN_CROSS);
  const char* flare_name = padmap_button_name(labels.kind, labels.layout, BTN_SQUARE);
  switch (g->state) {
    case PRISM_TITLE: {
      snprintf(l3, sizeof(l3), "HOLD %s TO FIRE - CATCH SHARDS WHEN THEY SHOW YOUR COLOUR: RED POWER, GREEN SPREAD, "
               "BLUE SPEED - %s FLARES A FULL PRISM", fire_name, flare_name);
      int w = 60, h = 23, x = 2, y = PRISM_FIELD_Y + 1;
      fb_rect(fb, x, y, w, h, C_RULE);
      fb_rect(fb, x + 1, y + 1, w - 2, h - 2, rgb(0, 0, 0));
      int tw = 0;
      for (const char* p = "PRISM"; *p; p++) {
        char ch[2] = {*p, 0};
        tw += text_width(ch) + 1;
      }
      draw_title_word(fb, x + (w - tw + 1) / 2, y + 2, now);
      if (g->best) {
        snprintf(l1, sizeof(l1), "%d", g->best);
        text_draw(fb, x + w - 2 - text_width(l1), y + 2, l1, rgb(255, 215, 80));
      }
      text_ticker(fb, x + 2, y + 9, w - 4, l3, rgb(170, 160, 220), now);
      int w2 = text_width("START") + 7, x2 = x + (w - w2) / 2;
      btn_draw(fb, x2, y + 16, labels.kind, labels.layout, BTN_CROSS, rgb(150, 140, 255));
      text_draw(fb, x2 + 7, y + 16, "START", rgb(255, 255, 255));
      break;
    }
    case PRISM_PAUSED: box(fb, now, "PAUSED", rgb(255, 255, 255), NULL, false, &labels, BTN_CROSS, "GO ON"); break;
    case PRISM_PLAYING: {
      uint32_t ticks = g->steps - g->stage_at;
      if (ticks < 60 && (g->stage > 1 || g->steps > 0)) {  // the stage banner
        snprintf(l1, sizeof(l1), "STAGE %d", g->stage);
        int w = text_width(l1);
        text_draw(fb, (64 - w) / 2, PRISM_FIELD_Y + 9, l1, (now / 150) % 2 ? rgb(255, 255, 255) : rgb(190, 150, 255));
      } else if (g->guardian_on && g->guardian_slot >= 0 && g->foes[g->guardian_slot].age < 50) {
        int w = text_width("GUARDIAN");
        text_draw(fb, (64 - w) / 2, PRISM_FIELD_Y + 1, "GUARDIAN", (now / 120) % 2 ? rgb(255, 90, 140) : rgb(255, 255, 255));
      }
      if (g->guardian_on && g->guardian_slot >= 0) {  // its life: a thin line under the bar
        const prism_foe_t* f = &g->foes[g->guardian_slot];
        int w = g->guardian_hp_max ? 62 * clampi(f->hp, 0, g->guardian_hp_max) / g->guardian_hp_max : 0;
        fb_rect(fb, 1, 6, 62, 1, rgb(40, 20, 50));
        fb_rect(fb, 1, 6, w, 1, rgb(255, 90, 140));
      }
      break;
    }
    case PRISM_OVER: {
      if ((int32_t)(now - g->ended_at) < PRISM_GUARD_MS) break;  // let the explosion play
      if (g->new_best) {
        snprintf(l3, sizeof(l3), "NEW BEST %d", g->score);
        box(fb, now, "GAME OVER", rgb(255, 120, 90), l3, false, &labels, BTN_CROSS, "AGAIN");
      } else {
        snprintf(l3, sizeof(l3), "%d - BEST %d", g->score, g->best);
        box(fb, now, "GAME OVER", rgb(255, 120, 90), l3, false, &labels, BTN_CROSS, "AGAIN");
      }
      break;
    }
  }
}
