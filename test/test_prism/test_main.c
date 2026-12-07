// PRISM (core/prism.c): the shooter on its own — the prism's shard maths, shard colour timing, firing (held,
// pulsed, pools capped), hits both ways, the rock, the flare, the guardian and the next stage, lives and game over,
// pause, determinism, an autopilot that reaches the guardian, goldens, and a cost check. How the app opens /
// pauses it: test_app.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unity.h>

#include "../golden.h"
#include "core/prism.h"

static prism_t g, g2;
static fb_t fb, fb2;
static uint32_t t;
static const prism_labels_t PS = {.kind = PAD_KIND_DUALSENSE, .layout = FACE_CONFIRM_BOTTOM};
static const prism_labels_t SWITCH = {.kind = PAD_KIND_SWITCH_PRO, .layout = FACE_CONFIRM_RIGHT};

void setUp(void) {
  memset(&g, 0, sizeof(g));
  prism_reset(&g, 1234);
  fb_clear(&fb);
  t = 1000;
}
void tearDown(void) {}

static int step_held(prism_t* p, uint32_t held, int lx, int ly) {
  prism_set_held(p, held, lx, ly, t);
  int ev = prism_tick(p, t);
  t += PRISM_TICK_MS;
  return ev;
}
static int step(uint32_t held) { return step_held(&g, held, 0, 0); }

static void start(void) {
  TEST_ASSERT_TRUE(prism_press(&g, BTN_CROSS, t));
  TEST_ASSERT_EQUAL(PRISM_PLAYING, g.state);
}
static int shots(const prism_t* p) {
  int n = 0;
  for (int i = 0; i < PRISM_SHOTS; i++) n += p->shots[i].used;
  return n;
}
static int hot(const prism_t* p) {
  int n = 0;
  for (int i = 0; i < PRISM_HOT; i++) n += p->hot[i].used;
  return n;
}
static int sx(void) { return (int)(g.x >> 8); }
static int sy(void) { return (int)(g.y >> 8); }

// An autopilot (what a decent player does): stay left, dodge the nearest enemy bullet coming at you, keep clear of
// the rock a few columns ahead, otherwise line up with the nearest enemy; always firing; catch shards.
static uint32_t autopilot(const prism_t* p) {
  int x = (int)(p->x >> 8), y = (int)(p->y >> 8) + 1;  // the ship's middle row
  int want = y;
  int best = 999;
  for (int i = 0; i < PRISM_FOES; i++) {
    const prism_foe_t* f = &p->foes[i];
    if (!f->kind) continue;
    int fx = (int)(f->x >> 8), fy = (int)(f->y >> 8) + 1;
    if (f->kind == FOE_GUARDIAN) fy = (int)(f->y >> 8) + 5;
    if (fx > x && fx - x < best) best = fx - x, want = fy;
  }
  for (int i = 0; i < PRISM_SHARDS; i++)
    if (p->shards[i].used && (p->shards[i].x >> 8) > x) want = (int)(p->shards[i].y >> 8);
  // dodge: any enemy bullet that will be near our column soon and near our row
  for (int i = 0; i < PRISM_HOT; i++) {
    const prism_bullet_t* b = &p->hot[i];
    if (!b->used) continue;
    int bx = (int)(b->x >> 8), by = (int)(b->y >> 8);
    if (bx >= x - 2 && bx <= x + 16 && by >= y - 3 && by <= y + 3) want = by <= y ? y + 6 : y - 6;
  }
  // the rock: the open rows in the next few columns
  int lo = PRISM_FIELD_Y, hi = 31;
  for (int dx = 0; dx < 10; dx++)
    for (int r = PRISM_FIELD_Y; r <= 31; r++)
      if (prism_rock(p, prism_col(p) + (uint32_t)(x + dx), r)) {
        if (r < PRISM_FIELD_Y + 12 && r + 2 > lo) lo = r + 2;
        if (r >= PRISM_FIELD_Y + 12 && r - 2 < hi) hi = r - 2;
      }
  if (want < lo) want = lo;
  if (want > hi) want = hi;
  uint32_t held = BTN_CROSS;
  if (want < y) held |= BTN_UP;
  if (want > y) held |= BTN_DOWN;
  if (x > 8) held |= BTN_LEFT;
  return held;
}

// ---------------------------------------------------------------- the prism

static void test_shards_set_power_spread_and_speed(void) {
  TEST_ASSERT_EQUAL_INT(1, prism_damage(&g));
  TEST_ASSERT_EQUAL_INT(1, prism_ways(&g));
  TEST_ASSERT_EQUAL_INT(8, prism_cooldown_ticks(&g));
  prism_add_shard(&g, SHARD_RED);
  TEST_ASSERT_EQUAL_INT(2, prism_damage(&g));
  prism_add_shard(&g, SHARD_GREEN);
  TEST_ASSERT_EQUAL_INT(3, prism_ways(&g));
  prism_add_shard(&g, SHARD_BLUE);
  TEST_ASSERT_EQUAL_INT(6, prism_cooldown_ticks(&g));
  // full: the oldest (red) falls out
  TEST_ASSERT_EQUAL_INT(SHARD_RED, prism_add_shard(&g, SHARD_GREEN));
  TEST_ASSERT_EQUAL_INT(1, prism_damage(&g));
  TEST_ASSERT_EQUAL_INT(3, prism_ways(&g));  // two greens: still 3-way (wider)
  prism_add_shard(&g, SHARD_GREEN);  // B G G: still two
  prism_add_shard(&g, SHARD_GREEN);  // G G G
  TEST_ASSERT_EQUAL_INT(5, prism_ways(&g));
  memset(g.slots, 0, sizeof(g.slots));
  for (int i = 0; i < 3; i++) prism_add_shard(&g, SHARD_BLUE);
  TEST_ASSERT_EQUAL_INT(3, prism_cooldown_ticks(&g));
  rgb_t c = prism_colour(&g);
  TEST_ASSERT_TRUE(c.b == 255 && c.r < 100);  // the ship shows its power: all blue
  memset(g.slots, 0, sizeof(g.slots));
  prism_add_shard(&g, SHARD_RED);
  prism_add_shard(&g, SHARD_GREEN);
  c = prism_colour(&g);
  TEST_ASSERT_TRUE(c.r > 200 && c.g > 200 && c.b < 150);  // red + green light = yellow
}

static void test_a_shard_cycles_its_colour_and_you_catch_the_one_showing(void) {
  prism_shard_t s = {.born = 100, .used = true};
  uint32_t per = PRISM_SHARD_CYCLE_MS / PRISM_TICK_MS;
  TEST_ASSERT_EQUAL(SHARD_RED, prism_shard_colour(&s, 100));
  TEST_ASSERT_EQUAL(SHARD_GREEN, prism_shard_colour(&s, 100 + per));
  TEST_ASSERT_EQUAL(SHARD_BLUE, prism_shard_colour(&s, 100 + 2 * per));
  TEST_ASSERT_EQUAL(SHARD_RED, prism_shard_colour(&s, 100 + 3 * per));
  // in play: a shard right on the ship, showing green → green
  start();
  step(0);
  g.shards[0] = (prism_shard_t){.x = g.x + 2 * 256, .y = g.y + 256, .born = g.steps - per, .used = true};
  int ev = step(0);
  TEST_ASSERT_TRUE(ev & PRISM_EV_SHARD);
  TEST_ASSERT_EQUAL(SHARD_GREEN, g.slots[0]);
  TEST_ASSERT_EQUAL_INT(25, g.score);
  TEST_ASSERT_FALSE(g.shards[0].used);
}

// ---------------------------------------------------------------- firing and hits

static void test_held_fire_auto_fires_and_a_press_fires_a_burst(void) {
  start();
  for (int i = 0; i < 20; i++) step(BTN_CROSS);
  TEST_ASSERT_TRUE(shots(&g) >= 2);
  // let them fly off, then one API press (no release info): a short burst, then it stops
  for (int i = 0; i < 40; i++) step(0);
  TEST_ASSERT_EQUAL_INT(0, shots(&g));
  TEST_ASSERT_TRUE(prism_press(&g, BTN_CROSS, t));
  for (int i = 0; i < 6; i++) step(0);
  TEST_ASSERT_TRUE(shots(&g) >= 1);
  for (int i = 0; i < 60; i++) step(0);
  TEST_ASSERT_EQUAL_INT(0, shots(&g));
}

static void test_pools_never_overflow_at_full_power(void) {
  start();
  for (int i = 0; i < 3; i++) prism_add_shard(&g, SHARD_GREEN);  // 5-way…
  g.slots[2] = SHARD_BLUE;                                       // …fast
  g.invuln_until = 0xffffffffu / 2;                              // can't die: just stress the pools
  g.lives = 99;
  for (int i = 0; i < 4000 && g.state == PRISM_PLAYING; i++) {
    step(BTN_CROSS | ((i / 40) % 2 ? BTN_UP : BTN_DOWN));
    TEST_ASSERT_TRUE(shots(&g) <= PRISM_SHOTS && hot(&g) <= PRISM_HOT && prism_foes_alive(&g) <= PRISM_FOES);
  }
}

static void test_shots_destroy_a_dart_for_points(void) {
  start();
  int slot = prism_spawn(&g, FOE_DART, sx() + 14, sy());
  TEST_ASSERT_TRUE(slot >= 0);
  g.foes[slot].vx = 0;
  int ev = 0;
  for (int i = 0; i < 20; i++) ev |= step(BTN_CROSS);
  TEST_ASSERT_TRUE(ev & PRISM_EV_KILL);
  TEST_ASSERT_EQUAL_INT(10, g.score);
  TEST_ASSERT_EQUAL(FOE_NONE, g.foes[slot].kind);
}

static void test_a_carrier_drops_a_shard(void) {
  start();
  int slot = prism_spawn(&g, FOE_CARRIER, sx() + 20, sy());
  g.foes[slot].carries = true;
  g.foes[slot].vx = 0;
  for (int i = 0; i < 160 && g.foes[slot].kind; i++) step(BTN_CROSS);
  TEST_ASSERT_EQUAL(FOE_NONE, g.foes[slot].kind);
  TEST_ASSERT_EQUAL_INT(50, g.score);
  int n = 0;
  for (int i = 0; i < PRISM_SHARDS; i++) n += g.shards[i].used;
  TEST_ASSERT_EQUAL_INT(1, n);
}

static void test_a_hit_costs_a_life_and_the_newest_shard_then_a_breather(void) {
  start();
  prism_add_shard(&g, SHARD_RED);
  prism_add_shard(&g, SHARD_BLUE);
  step(0);
  g.hot[0] = (prism_bullet_t){.x = g.x + 2 * 256, .y = g.y + 256, .used = true};
  g.hot[1] = (prism_bullet_t){.x = 50 * 256, .y = 10 * 256, .vx = -256, .used = true};
  int ev = step(0);
  TEST_ASSERT_TRUE(ev & PRISM_EV_HURT);
  TEST_ASSERT_EQUAL_INT(PRISM_LIVES - 1, g.lives);
  TEST_ASSERT_EQUAL(SHARD_RED, g.slots[0]);  // the blue (newest) went
  TEST_ASSERT_EQUAL(SHARD_NONE, g.slots[1]);
  TEST_ASSERT_EQUAL_INT(0, hot(&g));  // the other bullets vanish too: a breath
  // invulnerable for a while
  g.hot[0] = (prism_bullet_t){.x = g.x + 2 * 256, .y = g.y + 256, .used = true};
  ev = step(0);
  TEST_ASSERT_FALSE(ev & PRISM_EV_HURT);
  TEST_ASSERT_EQUAL_INT(PRISM_LIVES - 1, g.lives);
}

static void test_the_last_life_ends_the_run_with_a_best_and_a_restart_guard(void) {
  start();
  g.score = 120;
  g.lives = 1;
  step(0);
  g.hot[0] = (prism_bullet_t){.x = g.x + 2 * 256, .y = g.y + 256, .used = true};
  int ev = step(0);
  TEST_ASSERT_TRUE(ev & PRISM_EV_OVER);
  TEST_ASSERT_EQUAL(PRISM_OVER, g.state);
  TEST_ASSERT_TRUE(g.new_best);
  TEST_ASSERT_EQUAL_INT(120, g.best);
  TEST_ASSERT_FALSE(prism_press(&g, BTN_CROSS, t));  // panicked mashing: ignored
  t += PRISM_GUARD_MS;
  TEST_ASSERT_TRUE(prism_press(&g, BTN_CROSS, t));
  TEST_ASSERT_EQUAL(PRISM_PLAYING, g.state);
  TEST_ASSERT_EQUAL_INT(0, g.score);
  TEST_ASSERT_EQUAL_INT(120, g.best);  // kept for the session
  TEST_ASSERT_EQUAL_INT(PRISM_LIVES, g.lives);
}

// ---------------------------------------------------------------- the rock

static void test_the_canyon_always_leaves_room_and_starts_open(void) {
  start();
  for (uint32_t c = 0; c < 120; c++)
    for (int r = PRISM_FIELD_Y; r <= 31; r++) TEST_ASSERT_FALSE(prism_rock(&g, c, r));  // no walls at first
  g.invuln_until = 0xffffffffu / 2;
  g.lives = 99;
  int tallest = 0;
  for (int i = 0; i < 6000; i++) {
    step(0);
    uint32_t c = prism_col(&g) + 63;
    int open = 0, roof = 0;
    for (int r = PRISM_FIELD_Y; r <= 31; r++) open += !prism_rock(&g, c, r);
    for (int r = PRISM_FIELD_Y; r <= 31 && prism_rock(&g, c, r); r++) roof++;
    if (roof > tallest) tallest = roof;
    TEST_ASSERT_TRUE(open >= 15);
  }
  TEST_ASSERT_TRUE(tallest >= 2);  // it does have walls
}

static void test_flying_into_the_rock_costs_a_life(void) {
  start();
  // a wall right in front at the ship's row
  uint32_t c = prism_col(&g);
  for (uint32_t k = c; k < c + 12; k++) g.floor_[k & (PRISM_RING - 1)] = 10;
  g.y = 28 * 256;
  int ev = 0;
  for (int i = 0; i < 3; i++) ev |= step(0);
  TEST_ASSERT_TRUE(ev & PRISM_EV_HURT);
  TEST_ASSERT_TRUE(sy() + 1 < 31 - 10);  // put back in the open
}

// ---------------------------------------------------------------- the flare

static void test_the_flare_needs_a_full_prism_and_clears_the_screen(void) {
  start();
  step(0);
  for (int i = 0; i < 5; i++) g.hot[i] = (prism_bullet_t){.x = (40 + i) * 256, .y = 15 * 256, .vx = -100, .used = true};
  int slot = prism_spawn(&g, FOE_HOOK, 50, 20);
  g.foes[slot].vx = 0;
  prism_press(&g, BTN_SQUARE, t);  // empty prism: nothing
  step(0);
  TEST_ASSERT_EQUAL_INT(5, hot(&g));
  prism_add_shard(&g, SHARD_RED);
  prism_add_shard(&g, SHARD_BLUE);
  prism_add_shard(&g, SHARD_BLUE);
  prism_press(&g, BTN_SQUARE, t);
  int ev = step(0);
  TEST_ASSERT_TRUE(ev & PRISM_EV_FLARE);
  TEST_ASSERT_EQUAL_INT(0, hot(&g));
  TEST_ASSERT_EQUAL(FOE_NONE, g.foes[slot].kind);  // 6 damage: the hook's gone
  TEST_ASSERT_TRUE(g.flare_c.b == 255 && g.flare_c.r > 100);  // red + blue + blue: a violet wash
  TEST_ASSERT_EQUAL(SHARD_NONE, g.slots[0]);       // spent
  prism_render(&g, &fb, g.flare_at + 220, false, PS);  // the wash fading
  golden_check(&fb, "prism_flare");
}

// ---------------------------------------------------------------- the guardian

static void run_to_guardian(void) {
  g.invuln_until = 0xffffffffu / 2;
  g.lives = 99;
  for (int i = 0; i < 6000 && !g.guardian_on; i++) step(0);
  TEST_ASSERT_TRUE(g.guardian_on);
}

static void test_the_guardian_only_hurts_through_its_open_core_and_clears_the_stage(void) {
  start();
  g.scroll_q = (PRISM_STAGE_LEN - 2) * 256u;  // near the end of stage 1
  for (int i = 0; i < PRISM_FOES; i++) g.foes[i].kind = FOE_NONE;
  run_to_guardian();
  prism_foe_t* f = &g.foes[g.guardian_slot];
  int hp = f->hp;
  TEST_ASSERT_EQUAL_INT(30, hp);
  while ((f->x >> 8) > 50) step(0);  // it settles
  // closed core: shots spark off
  f->age = 0;
  g.y = f->y + 4 * 256;
  for (int i = 0; i < 30; i++) {
    f->age = (f->age / 120) * 120 + 10;  // hold it closed
    step(BTN_CROSS);
  }
  TEST_ASSERT_EQUAL_INT(hp, f->hp);
  // open core: they hurt
  for (int i = 0; i < 30; i++) {
    f->age = (f->age / 120) * 120 + 60;  // hold it open
    g.y = f->y + 4 * 256;
    step(BTN_CROSS);
  }
  TEST_ASSERT_TRUE(f->hp < hp);
  f->flash = 0;  // between hits: its own colours, core open
  prism_render(&g, &fb, t, false, PS);
  golden_check(&fb, "prism_guardian");
  // finish it
  int ev = 0;
  for (int i = 0; i < 600 && g.guardian_on; i++) {
    f->age = (f->age / 120) * 120 + 60;
    g.y = f->y + 4 * 256;
    ev |= step(BTN_CROSS);
  }
  TEST_ASSERT_TRUE(ev & PRISM_EV_CLEAR);
  TEST_ASSERT_EQUAL_INT(2, g.stage);
  TEST_ASSERT_TRUE(g.score >= 500);
  prism_render(&g, &fb, t, false, PS);
  golden_check(&fb, "prism_stage2_banner");
}

// ---------------------------------------------------------------- the whole thing

static void test_same_seed_same_inputs_same_run(void) {
  memset(&g2, 0, sizeof(g2));
  prism_reset(&g2, 1234);
  uint32_t t0 = t;
  TEST_ASSERT_TRUE(prism_press(&g, BTN_CROSS, t));
  TEST_ASSERT_TRUE(prism_press(&g2, BTN_CROSS, t));
  for (int i = 0; i < 1500; i++) {
    uint32_t h = autopilot(&g);
    prism_set_held(&g, h, 0, 0, t);
    prism_tick(&g, t);
    prism_set_held(&g2, autopilot(&g2), 0, 0, t);
    prism_tick(&g2, t);
    t += PRISM_TICK_MS;
  }
  (void)t0;
  TEST_ASSERT_EQUAL_MEMORY(&g, &g2, sizeof(g));
}

static void test_an_autopilot_reaches_the_guardian_and_the_ramp_finally_beats_it(void) {
  // Stage 1 is fair (a simple bot reaches the guardian most runs); the ramp is real (the same bot does not
  // play forever: walls grow, waves tighten, enemies fire more and faster each stage).
  int reached = 0, ended = 0, stages = 0, runs = 10;
  for (int s = 0; s < runs; s++) {
    memset(&g, 0, sizeof(g));
    prism_reset(&g, 7000u + (uint32_t)s * 7919u);
    start();
    bool met = false;
    for (int i = 0; i < 60000 && g.state == PRISM_PLAYING; i++) {
      step(autopilot(&g));
      met = met || g.guardian_on || g.stage > 1;
    }
    reached += met;
    ended += g.state == PRISM_OVER;
    stages += g.stage;
    char msg[96];
    snprintf(msg, sizeof(msg), "seed %d: %s at stage %d, score %d", s, g.state == PRISM_OVER ? "game over" : "still alive",
             g.stage, g.score);
    TEST_MESSAGE(msg);
  }
  char msg[80];
  snprintf(msg, sizeof(msg), "%d of %d reached guardian 1; %d runs ended; average stage %d.%d", reached, runs, ended,
           stages / runs, stages * 10 / runs % 10);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE_MESSAGE(reached >= runs / 2, msg);
  TEST_ASSERT_TRUE_MESSAGE(ended >= runs * 8 / 10, msg);
}

static void test_pause_stops_everything(void) {
  start();
  for (int i = 0; i < 10; i++) step(0);
  prism_press(&g, BTN_OPTIONS, t);
  TEST_ASSERT_EQUAL(PRISM_PAUSED, g.state);
  uint32_t q = g.scroll_q;
  for (int i = 0; i < 20; i++) step(BTN_CROSS);
  TEST_ASSERT_EQUAL_UINT32(q, g.scroll_q);
  TEST_ASSERT_TRUE(prism_press(&g, BTN_OPTIONS, t));
  step(0);
  step(0);
  TEST_ASSERT_TRUE(g.scroll_q > q);
}

// ---------------------------------------------------------------- goldens + cost

static void test_goldens_title_play_upgrade_and_over(void) {
  prism_render(&g, &fb, t, false, PS);
  golden_check(&fb, "prism_title");
  g.best = 1840;
  prism_render(&g, &fb, t + 2400, false, SWITCH);
  golden_check(&fb, "prism_title_best_switch");
  g.best = 0;
  start();
  g.invuln_until = 0;
  for (int i = 0; i < 400; i++) step(autopilot(&g));
  TEST_ASSERT_EQUAL(PRISM_PLAYING, g.state);
  prism_render(&g, &fb, t, true, PS);  // with the "!" of a waiting prompt
  golden_check(&fb, "prism_play");
  // full power: red + green + green → yellow-ish, wide 3-way, longer dashes
  memset(g.slots, 0, sizeof(g.slots));
  prism_add_shard(&g, SHARD_RED);
  prism_add_shard(&g, SHARD_GREEN);
  prism_add_shard(&g, SHARD_GREEN);
  int slot = prism_spawn(&g, FOE_CARRIER, 44, 16);
  g.foes[slot].carries = true;
  g.foes[slot].vx = 0;
  g.shards[0] = (prism_shard_t){.x = 30 * 256, .y = 24 * 256, .born = g.steps, .used = true};
  for (int i = 0; i < 6; i++) step(BTN_CROSS);
  prism_render(&g, &fb, t, false, PS);
  golden_check(&fb, "prism_upgrade");
  g.lives = 1;
  g.invuln_until = 0;
  g.score = 77;
  g.best = 300;
  g.hot[0] = (prism_bullet_t){.x = g.x + 2 * 256, .y = g.y + 256, .used = true};
  step(0);
  TEST_ASSERT_EQUAL(PRISM_OVER, g.state);
  prism_render(&g, &fb, g.ended_at + 200, false, PS);
  golden_check(&fb, "prism_over_boom");
  for (int i = 0; i < 40; i++) step(0);
  prism_render(&g, &fb, g.ended_at + PRISM_GUARD_MS + 1000, false, PS);
  golden_check(&fb, "prism_over");
  g.new_best = true;
  g.best = 77;
  prism_render(&g, &fb, g.ended_at + PRISM_GUARD_MS + 1000, false, SWITCH);
  golden_check(&fb, "prism_over_new_best_switch");
}

static void test_a_frame_is_cheap(void) {
  start();
  for (int i = 0; i < 3; i++) prism_add_shard(&g, SHARD_GREEN);
  g.invuln_until = 0xffffffffu / 2;
  g.lives = 99;
  clock_t c0 = clock();
  int frames = 0;
  for (int i = 0; i < 3000; i++, frames++) {
    step(autopilot(&g) | BTN_CROSS);
    prism_render(&g, &fb2, t, true, PS);
  }
  double ms = (double)(clock() - c0) * 1000.0 / CLOCKS_PER_SEC / frames;
  char msg[64];
  snprintf(msg, sizeof(msg), "%.4f ms per step + frame on the host", ms);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE_MESSAGE(ms < 0.5, msg);  // the device is ~10-20x slower and has 25 ms
}

static void test_state_is_small(void) {
  char msg[48];
  snprintf(msg, sizeof(msg), "prism_t = %u bytes", (unsigned)sizeof(prism_t));
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE(sizeof(prism_t) < 2048);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_shards_set_power_spread_and_speed);
  RUN_TEST(test_a_shard_cycles_its_colour_and_you_catch_the_one_showing);
  RUN_TEST(test_held_fire_auto_fires_and_a_press_fires_a_burst);
  RUN_TEST(test_pools_never_overflow_at_full_power);
  RUN_TEST(test_shots_destroy_a_dart_for_points);
  RUN_TEST(test_a_carrier_drops_a_shard);
  RUN_TEST(test_a_hit_costs_a_life_and_the_newest_shard_then_a_breather);
  RUN_TEST(test_the_last_life_ends_the_run_with_a_best_and_a_restart_guard);
  RUN_TEST(test_the_canyon_always_leaves_room_and_starts_open);
  RUN_TEST(test_flying_into_the_rock_costs_a_life);
  RUN_TEST(test_the_flare_needs_a_full_prism_and_clears_the_screen);
  RUN_TEST(test_the_guardian_only_hurts_through_its_open_core_and_clears_the_stage);
  RUN_TEST(test_same_seed_same_inputs_same_run);
  RUN_TEST(test_an_autopilot_reaches_the_guardian_and_the_ramp_finally_beats_it);
  RUN_TEST(test_pause_stops_everything);
  RUN_TEST(test_goldens_title_play_upgrade_and_over);
  RUN_TEST(test_a_frame_is_cheap);
  RUN_TEST(test_state_is_small);
  return UNITY_END();
}
