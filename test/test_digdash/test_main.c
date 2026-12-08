// DIGDASH (core/digdash.c): the pogo platformer on its own — walking and the forward-only camera (stand still and
// nothing scrolls), snappy jump arcs (full / short hop, coyote time), the pogo on each kind of thing (bounce height,
// the high bounce, the jump buffer), the chain and coin values, the swipe (seeds, crates, beetles), hearts, pits,
// walls, game over and restart, pause, the ground generator, determinism, an autopilot run, goldens. How the app
// opens / pauses it: test_app.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "../golden.h"
#include "core/digdash.h"

static digdash_t g, g2;
static fb_t fb;
static uint32_t t;
static const digdash_labels_t PS = {.kind = PAD_KIND_DUALSENSE, .layout = FACE_CONFIRM_BOTTOM};
static const digdash_labels_t SWITCH = {.kind = PAD_KIND_SWITCH_PRO, .layout = FACE_CONFIRM_RIGHT};
#define B(x) ((uint32_t)(x))  // roles are already bit masks (BTN_CROSS = 1 << 4): held = B(a) | B(b)
#define FLOOR 28

void setUp(void) {
  memset(&g, 0, sizeof(g));
  digdash_reset(&g, 1234);
  fb_clear(&fb);
  t = 1000;
}
void tearDown(void) {}

static int step_held(digdash_t* p, uint32_t held) {
  digdash_set_held(p, held, 0, t);
  int ev = digdash_tick(p, t);
  t += DIGDASH_TICK_MS;
  return ev;
}
static int step(uint32_t held) { return step_held(&g, held); }
static int steps(int n, uint32_t held) {
  int ev = 0;
  for (int i = 0; i < n; i++) ev |= step(held);
  return ev;
}
static void start(void) {
  TEST_ASSERT_TRUE(digdash_press(&g, BTN_CROSS, t));
  TEST_ASSERT_EQUAL(DIGDASH_PLAYING, g.state);
  t += DIGDASH_TICK_MS;  // the next step() runs one physics step
}
static void flat_floor(void) {
  for (int x = -8; x < 100; x++) digdash_set_floor(&g, x, FLOOR);
}
// A flat floor across the screen and the look-ahead, and nothing on it.
static void flatten(void) {
  flat_floor();
  digdash_clear(&g);
}
static int hx(void) { return digdash_hero_sx(&g); }
static int hy(void) { return digdash_hero_sy(&g); }
static int land(uint32_t held) {
  int n = 0;
  while (!g.on_ground && n++ < 200) step(held);
  return n;
}

// ---------------------------------------------------------------- walking

static void test_starts_standing_on_flat_ground_on_the_title(void) {
  TEST_ASSERT_EQUAL(DIGDASH_TITLE, g.state);
  for (int x = 0; x < 40; x++) TEST_ASSERT_EQUAL_INT(FLOOR, digdash_floor_at(&g, x));  // the first chunk is flat
  TEST_ASSERT_TRUE(g.on_ground);
  TEST_ASSERT_EQUAL_INT(FLOOR - DIGDASH_HERO_H, hy());
  TEST_ASSERT_EQUAL_INT(DIGDASH_LIVES, g.lives);
}

static void test_standing_still_nothing_scrolls(void) {
  start();
  flatten();
  int x0 = hx();
  int ev = steps(80, 0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_START);
  TEST_ASSERT_EQUAL_UINT32(0, g.scroll_q);  // a normal platformer: you move the camera, it doesn't move you
  TEST_ASSERT_EQUAL_INT(x0, hx());
}

static void test_walking_right_then_the_camera_follows_forward_only(void) {
  start();
  int x0 = hx();
  for (int i = 0; i < 20; i++) {
    flatten();
    step(B(BTN_RIGHT));
  }
  TEST_ASSERT_INT_WITHIN(1, x0 + 13, hx());  // 0.66 px a tick
  TEST_ASSERT_EQUAL_INT(1, g.facing);
  for (int i = 0; i < 100; i++) {
    flatten();
    step(B(BTN_RIGHT));
  }
  TEST_ASSERT_EQUAL_INT(DIGDASH_CAM_X, hx());  // the camera keeps you here
  TEST_ASSERT_TRUE(g.scroll_q > 40 * 256);
  uint32_t q = g.scroll_q;
  for (int i = 0; i < 100; i++) {
    flatten();
    step(B(BTN_LEFT));
  }
  TEST_ASSERT_EQUAL_UINT32(q, g.scroll_q);  // never back
  TEST_ASSERT_EQUAL_INT(0, hx());           // the left edge stops you
  TEST_ASSERT_EQUAL_INT(-1, g.facing);
}

static void test_a_keyboard_press_walks_a_short_pulse(void) {
  start();
  flatten();
  int x0 = hx();
  digdash_press(&g, BTN_RIGHT, t);
  steps(30, 0);
  TEST_ASSERT_INT_WITHIN(2, x0 + 6, hx());
}

// ---------------------------------------------------------------- jumping

static void test_a_full_jump_is_quick_not_floaty(void) {
  start();
  flatten();
  int ground_y = hy();
  digdash_press(&g, BTN_CROSS, t);
  int top = ground_y, air = 0, ev = 0;
  do {
    ev |= step(0);  // a keyboard press: no release, a full jump
    if (hy() < top) top = hy();
    air++;
  } while (!g.on_ground && air < 200);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_JUMP);
  printf("jump: %d px high, %d ticks (%d ms) in the air\n", ground_y - top, air, air * DIGDASH_TICK_MS);
  TEST_ASSERT_INT_WITHIN(1, 12, ground_y - top);
  TEST_ASSERT_TRUE(air <= 24);  // ≈ 0.5 s: snappy
  TEST_ASSERT_EQUAL_INT(ground_y, hy());
}

static int jump_height(int hold_ticks) {
  memset(&g, 0, sizeof(g));
  digdash_reset(&g, 1234);
  start();
  flatten();
  int ground_y = hy(), top = ground_y;
  digdash_press(&g, BTN_CROSS, t);
  for (int n = 0; n < 60 && (n == 0 || !g.on_ground); n++) {
    step(n < hold_ticks ? B(BTN_CROSS) : 0);
    if (hy() < top) top = hy();
  }
  return ground_y - top;
}

static void test_let_go_early_for_a_short_hop(void) {
  int full = jump_height(40), hop = jump_height(2);
  printf("held: %d px, tapped: %d px\n", full, hop);
  TEST_ASSERT_TRUE(full >= 11);
  TEST_ASSERT_TRUE(hop <= full / 2 + 1);
}

// Regression: a real controller holding ✕ (BTN_CROSS = 1 << 4) once read as ← and turned you round mid-jump.
static void test_holding_jump_never_turns_you_or_walks_you_back(void) {
  start();
  flatten();
  for (int i = 0; i < 10; i++) step(B(BTN_RIGHT));
  int32_t x0 = g.x;
  digdash_press(&g, BTN_CROSS, t);
  for (int i = 0; i < 12; i++) {
    flat_floor();
    step(B(BTN_RIGHT) | B(BTN_CROSS));
    TEST_ASSERT_EQUAL_INT(1, g.facing);
    TEST_ASSERT_TRUE(g.x > x0);
    x0 = g.x;
  }
  TEST_ASSERT_FALSE(g.pogo);  // nor does it count as ↓
  // and every other held role means only itself
  digdash_set_held(&g, B(BTN_CROSS) | B(BTN_SQUARE) | B(BTN_OPTIONS), 0, t);
  TEST_ASSERT_EQUAL_UINT32(B(BTN_CROSS) | B(BTN_SQUARE) | B(BTN_OPTIONS), g.held);
}

static void test_coyote_time_and_the_jump_buffer(void) {
  start();
  flatten();
  for (int x = hx() + DIGDASH_HERO_W; x < 100; x++) digdash_set_floor(&g, x, 0);  // a ledge right ahead
  int n = 0;
  while (g.on_ground && n++ < 40) step(B(BTN_RIGHT));
  TEST_ASSERT_FALSE(g.on_ground);
  step(B(BTN_RIGHT));  // a tick off the edge…
  digdash_press(&g, BTN_CROSS, t);
  int ev = step(B(BTN_RIGHT));
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_JUMP);  // …still jumps
  // the buffer: ✕ pressed a moment before landing jumps on landing
  memset(&g, 0, sizeof(g));
  digdash_reset(&g, 1234);
  start();
  flatten();
  digdash_press(&g, BTN_CROSS, t);
  steps(3, 0);
  for (int k = 0; k < 60 && !(g.vy > 0 && hy() + DIGDASH_HERO_H >= FLOOR - 5); k++) step(0);
  TEST_ASSERT_FALSE(g.on_ground);
  digdash_press(&g, BTN_CROSS, t);
  ev = steps(4, 0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_JUMP);
  TEST_ASSERT_TRUE(g.vy < 0);
}

static void test_the_shovel_only_goes_down_in_the_air(void) {
  start();
  flatten();
  digdash_press(&g, BTN_DOWN, t);
  TEST_ASSERT_FALSE(g.pogo);  // on the ground: nothing
  digdash_press(&g, BTN_CROSS, t);
  steps(3, 0);
  digdash_press(&g, BTN_DOWN, t);
  TEST_ASSERT_TRUE(g.pogo);
  digdash_press(&g, BTN_UP, t);
  TEST_ASSERT_FALSE(g.pogo);
  step(B(BTN_DOWN));  // a real controller holding ↓ in the air works too
  TEST_ASSERT_TRUE(g.pogo);
}

// ---------------------------------------------------------------- the pogo

// Jump, shovel down, and fall onto a thing placed under you. Returns the events.
static int pogo_onto(digdash_kind_t kind, uint32_t held) {
  flatten();
  digdash_press(&g, BTN_CROSS, t);
  steps(6, held);  // up in the air, clear of where the thing will stand
  digdash_press(&g, BTN_DOWN, t);
  int i = digdash_spawn(&g, kind, hx(), 0);
  TEST_ASSERT_TRUE(i >= 0);
  g.things[i].vx = 0;  // stays put for the test
  int ev = 0;
  for (int n = 0; n < 80 && !(ev & DIGDASH_EV_BOUNCE); n++) {
    g.things[i].x = g.x;  // keep it right under the shovel
    ev |= step(held);
  }
  return ev;
}

static void test_pogo_on_a_slime_bounces_kills_it_and_pops_coins(void) {
  start();
  int ev = pogo_onto(THING_SLIME, 0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_BOUNCE);
  TEST_ASSERT_EQUAL_INT(0, digdash_alive(&g, THING_SLIME));
  TEST_ASSERT_EQUAL_INT(2, digdash_coins_out(&g));
  TEST_ASSERT_EQUAL_INT(1, g.chain);
  TEST_ASSERT_TRUE(g.vy < 0);  // going up again
  TEST_ASSERT_TRUE(g.pogo);    // the shovel stays down for the next one
  TEST_ASSERT_EQUAL_INT(DIGDASH_LIVES, g.lives);
  TEST_ASSERT_EQUAL_UINT8(2, g.freeze);  // the hit-stop
}

static int bounce(uint32_t held, int* ticks_up) {
  memset(&g, 0, sizeof(g));
  digdash_reset(&g, 1234);
  start();
  pogo_onto(THING_MOUND, held);
  int y0 = hy(), top = y0, n = 0;
  steps(2, held);  // the hit-stop
  for (; n < 80 && g.vy < 0; n++) {
    flat_floor();
    step(held);
    if (hy() < top) top = hy();
  }
  if (ticks_up) *ticks_up = n;
  return y0 - top;
}

static void test_the_bounce_is_fast_and_holding_jump_goes_higher(void) {
  int up_low, up_high;
  int low = bounce(0, &up_low), high = bounce(B(BTN_CROSS), &up_high);
  printf("bounce: %d px in %d ticks; held: %d px in %d ticks\n", low, up_low, high, up_high);
  TEST_ASSERT_TRUE(low >= 9);
  TEST_ASSERT_TRUE(up_low <= 10);  // a quarter of a second to the top
  TEST_ASSERT_TRUE(high >= low + 3);
}

static void test_a_jump_press_just_before_the_bounce_counts_as_held(void) {
  start();
  flatten();
  digdash_press(&g, BTN_CROSS, t);
  steps(6, 0);
  digdash_press(&g, BTN_DOWN, t);
  int i = digdash_spawn(&g, THING_MOUND, hx(), 0);
  int ev = 0;
  for (int n = 0; n < 80 && !(ev & DIGDASH_EV_BOUNCE); n++) {
    g.things[i].x = g.x;
    if (g.vy > 0 && hy() + DIGDASH_POGO_H >= (int)(g.things[i].y >> 8) - 3) digdash_press(&g, BTN_CROSS, t);
    ev |= step(0);
  }
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_BOUNCE);
  TEST_ASSERT_EQUAL_INT(-DIGDASH_BOUNCE_HIGH, g.vy);
}

static void test_the_chain_grows_with_bounces_and_ends_on_the_ground(void) {
  start();
  pogo_onto(THING_MOUND, 0);
  TEST_ASSERT_EQUAL_INT(1, g.chain);
  for (int k = 0; k < 3; k++) {  // three more bounces on crates kept under you
    int i = digdash_spawn(&g, THING_CRATE, hx(), 0);
    int ev = 0;
    for (int n = 0; n < 100 && !(ev & DIGDASH_EV_BOUNCE); n++) {
      g.things[i].x = g.x;
      ev |= step(0);
    }
    TEST_ASSERT_TRUE(ev & DIGDASH_EV_BOUNCE);
  }
  TEST_ASSERT_EQUAL_INT(4, g.chain);
  int v = 0;  // the crate's coins are worth the chain
  for (int i = 0; i < DIGDASH_COINS; i++) v = g.coins[i].value > v ? g.coins[i].value : v;
  TEST_ASSERT_EQUAL_INT(4, v);
  digdash_clear(&g);
  land(0);
  TEST_ASSERT_TRUE(g.on_ground);
  TEST_ASSERT_EQUAL_INT(0, g.chain);
  TEST_ASSERT_FALSE(g.pogo);
  TEST_ASSERT_EQUAL_INT(4, g.best_chain);
}

static void test_coins_are_collected_for_their_value(void) {
  start();
  flatten();
  g.coins[0] = (digdash_coin_t){.x = g.x + 256, .y = g.y + 3 * 256, .value = 3, .age = 20};
  int ev = step(0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_COIN);
  TEST_ASSERT_EQUAL_INT(3, g.score);
  TEST_ASSERT_EQUAL_INT(0, digdash_coins_out(&g));
}

static void test_popped_coins_land_and_wait_for_you(void) {
  start();
  flatten();
  int i = digdash_spawn(&g, THING_CRATE, hx() + DIGDASH_HERO_W + 14, 0);
  g.things[i].x = g.x + (DIGDASH_HERO_W + 2) * 256;  // in reach of the swipe
  digdash_press(&g, BTN_SQUARE, t);
  step(0);
  TEST_ASSERT_EQUAL(THING_NONE, g.things[i].kind);
  TEST_ASSERT_EQUAL_INT(4, digdash_coins_out(&g));
  steps(60, 0);
  int resting = 0;
  for (int k = 0; k < DIGDASH_COINS; k++) resting += g.coins[k].value && !g.coins[k].vy && !g.coins[k].vx;
  TEST_ASSERT_TRUE(resting >= 1);  // they sit on the ground
  int before = g.score;
  for (int n = 0; n < 40; n++) {
    flat_floor();
    step(B(BTN_RIGHT));
  }
  TEST_ASSERT_TRUE(g.score > before);  // walk over them to pick them up
}

// ---------------------------------------------------------------- hurting

static void test_touching_an_enemy_without_the_shovel_hurts_and_knocks_you_back(void) {
  start();
  flatten();
  int i = digdash_spawn(&g, THING_SLIME, hx() + 8, 0);
  g.things[i].vx = -256;  // walks into you
  int ev = 0;
  for (int n = 0; n < 30 && !(ev & DIGDASH_EV_HURT); n++) ev |= step(0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_HURT);
  TEST_ASSERT_EQUAL_INT(DIGDASH_LIVES - 1, g.lives);
  TEST_ASSERT_TRUE(g.vy < 0);
  TEST_ASSERT_TRUE(g.knock > 0);
  int lives = g.lives;  // then a moment of safety
  steps(10, 0);
  TEST_ASSERT_EQUAL_INT(lives, g.lives);
}

static void test_mounds_and_crates_never_hurt(void) {
  start();
  flatten();
  digdash_spawn(&g, THING_MOUND, hx() + 8, 0);
  digdash_spawn(&g, THING_CRATE, hx() + 18, 0);
  for (int n = 0; n < 60; n++) {
    flat_floor();
    step(B(BTN_RIGHT));
  }
  TEST_ASSERT_EQUAL_INT(DIGDASH_LIVES, g.lives);
}

static void test_a_beetle_shrugs_off_the_shovel_until_the_swipe_flips_it(void) {
  start();
  int ev = pogo_onto(THING_BEETLE, 0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_BOUNCE);
  TEST_ASSERT_EQUAL_INT(1, digdash_alive(&g, THING_BEETLE));  // armour: just a bounce
  TEST_ASSERT_EQUAL_INT(0, digdash_coins_out(&g));
  digdash_clear(&g);
  land(0);
  int i = digdash_spawn(&g, THING_BEETLE, hx() + DIGDASH_HERO_W + 2, 0);
  g.things[i].vx = 0;
  TEST_ASSERT_TRUE(digdash_press(&g, BTN_SQUARE, t));
  ev = step(0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_SWIPE);
  TEST_ASSERT_TRUE(g.things[i].stun > 0);
  TEST_ASSERT_EQUAL_INT(DIGDASH_LIVES, g.lives);
  int lives = g.lives;  // on its back it's harmless…
  g.things[i].x = g.x;
  steps(4, 0);
  TEST_ASSERT_EQUAL_INT(lives, g.lives);
  digdash_press(&g, BTN_CROSS, t);  // …and a pogo finishes it for 5 coins
  steps(6, 0);
  digdash_press(&g, BTN_DOWN, t);
  ev = 0;
  for (int n = 0; n < 80 && !(ev & DIGDASH_EV_BOUNCE); n++) {
    g.things[i].x = g.x;
    ev |= step(0);
  }
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_BOUNCE);
  TEST_ASSERT_EQUAL(THING_NONE, g.things[i].kind);
  TEST_ASSERT_EQUAL_INT(5, digdash_coins_out(&g));
}

static void test_the_swipe_knocks_a_seed_back_into_the_spitter(void) {
  start();
  flatten();
  int sp = digdash_spawn(&g, THING_SPITTER, 50, 0);
  TEST_ASSERT_TRUE(sp >= 0);
  int s = digdash_shoot(&g, hx() + DIGDASH_HERO_W + 4, hy() + 4);
  TEST_ASSERT_TRUE(s >= 0);
  digdash_press(&g, BTN_SQUARE, t);
  int ev = steps(4, 0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_SWIPE);
  TEST_ASSERT_TRUE(g.seeds[s].friendly);
  TEST_ASSERT_TRUE(g.seeds[s].vx > 0);
  for (int n = 0; n < 80 && g.things[sp].kind; n++) step(0);
  TEST_ASSERT_EQUAL(THING_NONE, g.things[sp].kind);
  TEST_ASSERT_EQUAL_INT(DIGDASH_LIVES, g.lives);
}

static void test_an_unswiped_seed_hurts(void) {
  start();
  flatten();
  digdash_shoot(&g, hx() + 10, hy() + 4);
  int ev = steps(20, 0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_HURT);
  TEST_ASSERT_EQUAL_INT(DIGDASH_LIVES - 1, g.lives);
}

static void test_the_shovel_swipe_kills_a_slime_in_front_not_behind(void) {
  start();
  flatten();
  int front = digdash_spawn(&g, THING_SLIME, hx() + DIGDASH_HERO_W + 3, 0);
  int behind = digdash_spawn(&g, THING_SLIME, hx() - 8, 0);
  g.things[front].vx = g.things[behind].vx = 0;
  TEST_ASSERT_TRUE(digdash_press(&g, BTN_CIRCLE, t));  // the swipe button (bottom face button on the controller)
  int ev = steps(3, 0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_SWIPE);
  TEST_ASSERT_EQUAL(THING_NONE, g.things[front].kind);
  TEST_ASSERT_EQUAL(THING_SLIME, g.things[behind].kind);
  TEST_ASSERT_EQUAL_INT(1, digdash_coins_out(&g));
}

static void test_the_swipe_has_a_cooldown(void) {
  start();
  flatten();
  digdash_press(&g, BTN_SQUARE, t);
  uint8_t id = g.swing_id;
  step(0);
  digdash_press(&g, BTN_SQUARE, t);
  TEST_ASSERT_EQUAL_UINT8(id, g.swing_id);  // too soon
  steps(DIGDASH_SWIPE_COOL, 0);
  digdash_press(&g, BTN_SQUARE, t);
  TEST_ASSERT_NOT_EQUAL(id, g.swing_id);
}

// ---------------------------------------------------------------- the ground

static void test_a_pit_costs_a_heart_and_puts_you_back_on_ground(void) {
  start();
  flatten();
  for (int x = -8; x < 30; x++) digdash_set_floor(&g, x, 0);  // the floor falls away
  int ev = 0;
  for (int n = 0; n < 100 && !(ev & DIGDASH_EV_HURT); n++) ev |= step(0);
  TEST_ASSERT_TRUE(ev & DIGDASH_EV_HURT);
  TEST_ASSERT_EQUAL_INT(DIGDASH_LIVES - 1, g.lives);
  for (int k = 0; k < DIGDASH_HERO_W; k++) TEST_ASSERT_TRUE(digdash_floor_at(&g, hx() + k) != 0);  // over ground again
  TEST_ASSERT_TRUE(g.on_ground);  // standing, not dropped mid-air beside the pit
}

static void test_a_tall_step_is_a_wall_a_small_one_you_walk_up(void) {
  start();
  flatten();
  for (int x = hx() + 8; x < 100; x++) digdash_set_floor(&g, x, FLOOR - 2);  // 2 px up: walk up
  steps(30, B(BTN_RIGHT));
  TEST_ASSERT_EQUAL_INT(FLOOR - 2 - DIGDASH_HERO_H, hy());
  int wall = hx() + 8, wall_w = (int)(g.x >> 8) + 8;  // screen + world columns (the camera may move)
  for (int x = wall; x < 100; x++) digdash_set_floor(&g, x, FLOOR - 7);  // 5 px more: a wall
  steps(40, B(BTN_RIGHT));
  TEST_ASSERT_EQUAL_INT(wall_w - DIGDASH_HERO_W, (int)(g.x >> 8));  // stopped against it
  digdash_press(&g, BTN_CROSS, t);                                  // jump it
  steps(40, B(BTN_RIGHT));
  TEST_ASSERT_TRUE((int)(g.x >> 8) > wall_w);
  TEST_ASSERT_EQUAL_INT(FLOOR - 7 - DIGDASH_HERO_H, hy());
}

static void test_the_generator_stays_fair(void) {
  int widest = 0, run = 0, lo = 99, hi = 0, pits = 0, things = 0, prev = FLOOR, tallest = 0;
  for (uint32_t col = 0; col < 6000; col++) {
    g.scroll_q = col << 8;
    digdash_fill(&g);  // what each step does: keep the ground generated ahead of the camera
    things += digdash_alive(&g, THING_NONE);
    digdash_clear(&g);
    int f = digdash_floor_at(&g, 0);
    if (!f) {
      if (++run == 1) pits++;
    } else {
      run = 0;
      if (f < lo) lo = f;
      if (f > hi) hi = f;
      if (prev - f > tallest) tallest = prev - f;
      prev = f;
    }
    if (run > widest) widest = run;
  }
  printf("6000 columns: %d pits, widest %d, ground rows %d..%d, tallest step up %d\n", pits, widest, lo, hi, tallest);
  TEST_ASSERT_TRUE(pits > 20);
  TEST_ASSERT_TRUE(widest <= 20);
  TEST_ASSERT_TRUE(lo >= 24 && hi <= 29);
  TEST_ASSERT_TRUE(tallest <= 10);  // a full jump clears any step (12 px)
  TEST_ASSERT_TRUE(things > 0);
}

// ---------------------------------------------------------------- the run

static void fall_three_times(void) {
  for (int k = 0; k < DIGDASH_LIVES && g.state == DIGDASH_PLAYING; k++) {
    for (int x = -8; x < 100; x++) digdash_set_floor(&g, x, 0);
    for (int n = 0; n < 100 && g.state == DIGDASH_PLAYING && g.lives > DIGDASH_LIVES - 1 - k; n++) step(0);
  }
}

static void test_three_hearts_then_game_over_then_again(void) {
  start();
  fall_three_times();
  TEST_ASSERT_EQUAL(DIGDASH_OVER, g.state);
  TEST_ASSERT_FALSE(digdash_press(&g, BTN_CROSS, t));  // the guard: panicked mashing doesn't restart
  t += DIGDASH_GUARD_MS;
  TEST_ASSERT_TRUE(digdash_press(&g, BTN_CROSS, t));
  TEST_ASSERT_EQUAL(DIGDASH_PLAYING, g.state);
  TEST_ASSERT_EQUAL_INT(DIGDASH_LIVES, g.lives);
}

static void test_a_new_best_is_kept_across_runs(void) {
  start();
  g.score = 37;
  fall_three_times();
  TEST_ASSERT_EQUAL(DIGDASH_OVER, g.state);
  TEST_ASSERT_TRUE(g.new_best);
  TEST_ASSERT_EQUAL_INT(37, g.best);
  digdash_reset(&g, 99);
  TEST_ASSERT_EQUAL_INT(37, g.best);
}

static void test_pause_freezes_and_resumes(void) {
  start();
  steps(5, B(BTN_RIGHT));
  TEST_ASSERT_TRUE(digdash_press(&g, BTN_OPTIONS, t));
  TEST_ASSERT_EQUAL(DIGDASH_PAUSED, g.state);
  int32_t x = g.x;
  t += 5000;
  steps(10, B(BTN_RIGHT));
  TEST_ASSERT_EQUAL_INT32(x, g.x);
  digdash_press(&g, BTN_CROSS, t);
  TEST_ASSERT_EQUAL(DIGDASH_PLAYING, g.state);
  steps(2, B(BTN_RIGHT));
  TEST_ASSERT_TRUE(g.x > x && g.x < x + 4 * 256);  // no fast-forward after the pause
}

// An autopilot (what a decent player does): walk right; shovel down whenever airborne and falling; jump pits, walls
// and walkers; time a jump to come down on a bat (never straight up into one); pogo slimes; swipe spitters, seeds and beetles.
static uint32_t autopilot(digdash_t* p, uint32_t now) {
  int x = digdash_hero_sx(p), y = digdash_hero_sy(p);
  uint32_t held = B(BTN_RIGHT);
  if (!p->on_ground) {
    if (!p->pogo && p->vy > 0) held |= B(BTN_DOWN);
    return held;
  }
  bool jump = false, bat_over = false;
  for (int k = DIGDASH_HERO_W; k < DIGDASH_HERO_W + 4; k++) {
    int f = digdash_floor_at(p, x + k);
    if (!f || f < y + DIGDASH_HERO_H - 2) jump = true;
  }
  for (int i = 0; i < DIGDASH_THINGS; i++) {
    const digdash_thing_t* th = &p->things[i];
    if (!th->kind) continue;
    int dx = (int)((int32_t)(th->x - (int32_t)p->scroll_q) >> 8) - x;
    if (th->kind == THING_BAT) {
      if (dx >= 8 && dx <= 11) jump = true;
      if (dx >= -5 && dx < 8) bat_over = true;
    } else if (th->kind == THING_SPITTER || (th->kind == THING_BEETLE && !th->stun)) {
      if (dx > DIGDASH_HERO_W - 1 && dx < DIGDASH_HERO_W + 7) digdash_press(p, BTN_CIRCLE, now);  // swipe it
    } else if (dx > DIGDASH_HERO_W && dx < DIGDASH_HERO_W + 6) {
      jump = true;  // mounds, crates, a stunned beetle: pogo them
    }
  }
  for (int i = 0; i < DIGDASH_SEEDS; i++)
    if (p->seeds[i].used && !p->seeds[i].friendly) {
      int dx = (int)((int32_t)(p->seeds[i].x - (int32_t)p->scroll_q) >> 8) - x;
      if (dx > 0 && dx < DIGDASH_HERO_W + 7) digdash_press(p, BTN_CIRCLE, now);
    }
  bool pit_now = !digdash_floor_at(p, x + DIGDASH_HERO_W) || !digdash_floor_at(p, x + DIGDASH_HERO_W + 1);
  if (jump && (!bat_over || pit_now)) {
    digdash_press(p, BTN_CROSS, now);
    held |= B(BTN_CROSS);
  }
  return held;
}

static void test_an_autopilot_bounces_its_way_along(void) {
  start();
  int bounces = 0;
  for (int n = 0; n < 40 * 90 && g.state == DIGDASH_PLAYING; n++) {
    uint32_t held = autopilot(&g, t);
    int ev = step(held);
    bounces += (ev & DIGDASH_EV_BOUNCE) != 0;
    if (getenv("DIGDASH_DEBUG") && (ev & DIGDASH_EV_HURT)) {
      printf("HURT at col %u: hero %d,%d vy %d pogo %d ground %d\n", (unsigned)(g.scroll_q >> 8), hx(), hy(), (int)g.vy,
             g.pogo, g.on_ground);
      for (int i = 0; i < DIGDASH_THINGS; i++)
        if (g.things[i].kind)
          printf("   %s at %d,%d vx %d\n", digdash_kind_name(g.things[i].kind),
                 (int)((int32_t)(g.things[i].x - (int32_t)g.scroll_q) >> 8), (int)(g.things[i].y >> 8), (int)g.things[i].vx);
    }
  }
  printf("autopilot: column %u, gold %d, %d bounces, best chain %d, %d hearts\n", (unsigned)(g.scroll_q >> 8), g.score,
         bounces, g.best_chain, g.lives);
  TEST_ASSERT_TRUE(bounces >= 3);  // a simple bot: a sanity check that the run is playable, not a skill bar
  TEST_ASSERT_TRUE(g.score >= 8);
  TEST_ASSERT_TRUE((g.scroll_q >> 8) >= 350);
}

static void test_same_seed_same_inputs_same_run(void) {
  memset(&g2, 0, sizeof(g2));
  digdash_reset(&g2, 1234);
  start();
  digdash_press(&g2, BTN_CROSS, t - DIGDASH_TICK_MS);
  for (int n = 0; n < 1500; n++) {
    uint32_t h1 = autopilot(&g, t);
    uint32_t h2 = autopilot(&g2, t);
    TEST_ASSERT_EQUAL_UINT32(h1, h2);
    digdash_set_held(&g, h1, 0, t);
    digdash_set_held(&g2, h2, 0, t);
    digdash_tick(&g, t);
    digdash_tick(&g2, t);
    t += DIGDASH_TICK_MS;
  }
  TEST_ASSERT_EQUAL_MEMORY(&g, &g2, sizeof(g));
}

// ---------------------------------------------------------------- goldens

static void test_golden_frames(void) {
  digdash_render(&g, &fb, 0, false, PS);
  golden_check(&fb, "digdash_title");
  digdash_render(&g, &fb, 0, false, SWITCH);
  golden_check(&fb, "digdash_title_switch");
  start();
  flatten();
  digdash_spawn(&g, THING_SLIME, 20, 0);
  digdash_spawn(&g, THING_MOUND, 28, 0);
  digdash_spawn(&g, THING_BEETLE, 39, 0);
  digdash_spawn(&g, THING_BAT, 47, 12);
  digdash_spawn(&g, THING_CRATE, 57, 0);
  for (int i = 0; i < DIGDASH_THINGS; i++) g.things[i].vx = 0;
  steps(2, 0);
  g.score = 128;
  digdash_render(&g, &fb, 0, false, PS);
  golden_check(&fb, "digdash_playing");
  // mid-bounce, the shovel down, a chain going
  pogo_onto(THING_MOUND, 0);
  g.chain = 3;
  steps(4, 0);
  digdash_render(&g, &fb, 0, false, PS);
  golden_check(&fb, "digdash_bounce");
  // walking left, then the swipe swing, with Claude waiting: the ! top right
  digdash_clear(&g);
  land(0);
  steps(5, B(BTN_LEFT));
  digdash_press(&g, BTN_SQUARE, t);
  step(B(BTN_LEFT));
  digdash_render(&g, &fb, 0, true, PS);
  golden_check(&fb, "digdash_swipe");  // the wind-up: shovel raised
  steps(2, 0);
  digdash_render(&g, &fb, 0, false, PS);
  golden_check(&fb, "digdash_swipe_out");  // the sweep: shovel flat out front, the arc behind it
  digdash_press(&g, BTN_OPTIONS, t);
  digdash_render(&g, &fb, 0, false, PS);
  golden_check(&fb, "digdash_paused");
  digdash_press(&g, BTN_OPTIONS, t);
  g.score = 52;
  g.best = 0;
  fall_three_times();
  TEST_ASSERT_EQUAL(DIGDASH_OVER, g.state);
  digdash_render(&g, &fb, g.ended_at + DIGDASH_GUARD_MS, false, PS);
  golden_check(&fb, "digdash_over_new_best");
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_starts_standing_on_flat_ground_on_the_title);
  RUN_TEST(test_standing_still_nothing_scrolls);
  RUN_TEST(test_walking_right_then_the_camera_follows_forward_only);
  RUN_TEST(test_a_keyboard_press_walks_a_short_pulse);
  RUN_TEST(test_a_full_jump_is_quick_not_floaty);
  RUN_TEST(test_let_go_early_for_a_short_hop);
  RUN_TEST(test_holding_jump_never_turns_you_or_walks_you_back);
  RUN_TEST(test_coyote_time_and_the_jump_buffer);
  RUN_TEST(test_the_shovel_only_goes_down_in_the_air);
  RUN_TEST(test_pogo_on_a_slime_bounces_kills_it_and_pops_coins);
  RUN_TEST(test_the_bounce_is_fast_and_holding_jump_goes_higher);
  RUN_TEST(test_a_jump_press_just_before_the_bounce_counts_as_held);
  RUN_TEST(test_the_chain_grows_with_bounces_and_ends_on_the_ground);
  RUN_TEST(test_coins_are_collected_for_their_value);
  RUN_TEST(test_popped_coins_land_and_wait_for_you);
  RUN_TEST(test_touching_an_enemy_without_the_shovel_hurts_and_knocks_you_back);
  RUN_TEST(test_mounds_and_crates_never_hurt);
  RUN_TEST(test_a_beetle_shrugs_off_the_shovel_until_the_swipe_flips_it);
  RUN_TEST(test_the_swipe_knocks_a_seed_back_into_the_spitter);
  RUN_TEST(test_an_unswiped_seed_hurts);
  RUN_TEST(test_the_shovel_swipe_kills_a_slime_in_front_not_behind);
  RUN_TEST(test_the_swipe_has_a_cooldown);
  RUN_TEST(test_a_pit_costs_a_heart_and_puts_you_back_on_ground);
  RUN_TEST(test_a_tall_step_is_a_wall_a_small_one_you_walk_up);
  RUN_TEST(test_the_generator_stays_fair);
  RUN_TEST(test_three_hearts_then_game_over_then_again);
  RUN_TEST(test_a_new_best_is_kept_across_runs);
  RUN_TEST(test_pause_freezes_and_resumes);
  RUN_TEST(test_an_autopilot_bounces_its_way_along);
  RUN_TEST(test_same_seed_same_inputs_same_run);
  RUN_TEST(test_golden_frames);
  return UNITY_END();
}
