// LANDER (core/lander.c): the game on its own — physics determinism, fuel, touchdown thresholds, pads, levels,
// ships, pause (OPTIONS), restart guard, the "!" indicator, render goldens. How the app opens / pauses / ticks
// it: test_app.
#include <string.h>
#include <unity.h>

#include "../golden.h"
#include "core/lander.h"

static lander_t g;
static fb_t fb;
static const lander_labels_t PS = {.kind = PAD_KIND_DUALSENSE, .layout = FACE_CONFIRM_BOTTOM};

void setUp(void) {
  memset(&g, 0, sizeof(g));
  lander_reset(&g, 1234);
  fb_clear(&fb);
}
void tearDown(void) {}

// Launch at t and stop the launch pulse at once, so the ship just falls (no engine) from then on.
static uint32_t launch_coasting(uint32_t t) {
  TEST_ASSERT_TRUE(lander_press(&g, BTN_CROSS, t));
  TEST_ASSERT_EQUAL(LANDER_PLAYING, g.state);
  g.thrust_until = t;
  return t;
}

// Puts the ship upright over column cx, body centre on row `row` (bottom of the row: one more px down = next row).
static void place(int cx, int row, int32_t vx, int32_t vy, int angle) {
  g.x = cx * LANDER_ONE;
  g.y = (row + 1) * LANDER_ONE - 1;
  g.vx = vx;
  g.vy = vy;
  g.angle = (int8_t)angle;
  g.wind = 0;
}

// Over the middle of pad i, feet one row above it, moving so that after one step's gravity vy == vy_final.
static void over_pad(int i, int32_t vx, int32_t vy_final, int angle) {
  const lander_pad_t* p = &g.pads[i];
  place(p->x0 + p->w / 2, p->y - 3, vx, vy_final - LANDER_GRAVITY, angle);
}

static int wide_pad(void) { return g.pads[0].w > g.pads[1].w ? 0 : 1; }

static void test_new_game_is_level_one_ready_with_three_ships(void) {
  TEST_ASSERT_EQUAL(LANDER_READY, g.state);
  TEST_ASSERT_EQUAL_INT(1, g.level);
  TEST_ASSERT_EQUAL_INT(LANDER_SHIPS, g.ships);
  TEST_ASSERT_EQUAL_INT(400, g.fuel);
  TEST_ASSERT_EQUAL_INT(2, g.n_pads);
  TEST_ASSERT_EQUAL_INT(0, g.score);
  int32_t y = g.y;
  TEST_ASSERT_EQUAL_INT(0, lander_tick(&g, 100000));  // nothing falls before the launch
  TEST_ASSERT_EQUAL_INT32(y, g.y);
  TEST_ASSERT_FALSE(lander_press(&g, BTN_LEFT, 0));  // no rotating on the pad either
}

static void test_terrain_is_deterministic_per_seed_and_pads_are_flat(void) {
  lander_t a, b;
  memset(&a, 0, sizeof(a));
  memset(&b, 0, sizeof(b));
  lander_reset(&a, 42);
  lander_reset(&b, 42);
  TEST_ASSERT_EQUAL_MEMORY(a.ground, b.ground, sizeof(a.ground));
  TEST_ASSERT_EQUAL_INT32(a.x, b.x);
  lander_reset(&b, 43);
  TEST_ASSERT_TRUE(memcmp(a.ground, b.ground, sizeof(a.ground)) != 0);
  for (int i = 0; i < a.n_pads; i++)
    for (int x = a.pads[i].x0; x < a.pads[i].x0 + a.pads[i].w; x++) TEST_ASSERT_EQUAL_INT(a.pads[i].y, a.ground[x]);
  for (int x = 0; x < LANDER_W; x++) TEST_ASSERT_TRUE(a.ground[x] >= 14 && a.ground[x] <= 30);
}

static void test_same_seed_and_inputs_fly_the_same(void) {
  lander_t runs[2];
  for (int r = 0; r < 2; r++) {
    lander_t* p = &runs[r];
    memset(p, 0, sizeof(*p));
    lander_reset(p, 777);
    uint32_t t = 1000;
    lander_press(p, BTN_CROSS, t);
    for (int k = 0; k < 120; k++) {
      t += 17;  // frame times that don't line up with the 25 ms step
      if (k == 10) lander_press(p, BTN_RIGHT, t);
      if (k == 30) lander_press(p, BTN_UP, t);
      lander_set_held(p, k > 40 && k < 60 ? BTN_CROSS : 0, 0, t);
      lander_tick(p, t);
    }
  }
  TEST_ASSERT_EQUAL_INT32(runs[0].x, runs[1].x);
  TEST_ASSERT_EQUAL_INT32(runs[0].y, runs[1].y);
  TEST_ASSERT_EQUAL_INT32(runs[0].vx, runs[1].vx);
  TEST_ASSERT_EQUAL_INT32(runs[0].vy, runs[1].vy);
  TEST_ASSERT_EQUAL_INT(runs[0].fuel, runs[1].fuel);
  TEST_ASSERT_EQUAL_UINT32(runs[0].steps, runs[1].steps);
  TEST_ASSERT_EQUAL(runs[0].state, runs[1].state);
}

static void test_gravity_steps_every_25ms_from_the_clock(void) {
  uint32_t t = launch_coasting(1000);
  place(32, 9, 0, 0, 0);
  lander_tick(&g, t + 75);  // steps at +0 +25 +50 +75
  TEST_ASSERT_EQUAL_UINT32(4, g.steps);
  TEST_ASSERT_EQUAL_INT32(4 * LANDER_GRAVITY, g.vy);
  lander_tick(&g, t + 99);
  TEST_ASSERT_EQUAL_UINT32(4, g.steps);
  TEST_ASSERT_EQUAL_INT(400, g.fuel);  // coasting burns nothing
}

static void test_holding_thrust_burns_one_fuel_per_step_and_climbs(void) {
  uint32_t t = launch_coasting(0);
  place(32, 11, 0, 0, 0);
  lander_set_held(&g, BTN_CROSS, 0, t);
  int ev = lander_tick(&g, t);
  TEST_ASSERT_TRUE(ev & LANDER_EV_THRUST);  // the engine lit: the app rumbles once
  TEST_ASSERT_EQUAL_INT(399, g.fuel);
  TEST_ASSERT_EQUAL_INT32(LANDER_GRAVITY - LANDER_THRUST, g.vy);
  ev = lander_tick(&g, t + 25);
  TEST_ASSERT_FALSE(ev & LANDER_EV_THRUST);  // still burning: no new event
  TEST_ASSERT_EQUAL_INT(398, g.fuel);
  lander_set_held(&g, 0, 0, t + 30);
  lander_tick(&g, t + 50);
  TEST_ASSERT_EQUAL_INT(398, g.fuel);  // let go: engine off at once
  TEST_ASSERT_FALSE(g.thrusting);
}

static void test_a_press_without_release_info_pulses_the_engine(void) {
  uint32_t t = launch_coasting(0);
  place(32, 11, 0, 0, 0);
  lander_press(&g, BTN_UP, t);  // keyboard / API: no hold information
  lander_set_held(&g, 0, 0, t);
  lander_tick(&g, t + LANDER_PULSE_MS + 100);
  TEST_ASSERT_EQUAL_INT(400 - LANDER_PULSE_MS / LANDER_TICK_MS - 1, g.fuel);  // steps at 0,25..175
}

static void test_no_fuel_no_thrust_and_one_empty_event(void) {
  uint32_t t = launch_coasting(0);
  place(32, 11, 0, 0, 0);
  g.fuel = 1;
  lander_set_held(&g, BTN_CROSS, 0, t);
  lander_tick(&g, t);
  TEST_ASSERT_EQUAL_INT(0, g.fuel);
  int32_t vy = g.vy;
  int ev = lander_tick(&g, t + 25);
  TEST_ASSERT_TRUE(ev & LANDER_EV_EMPTY);
  TEST_ASSERT_EQUAL_INT32(vy + LANDER_GRAVITY, g.vy);  // just falls
  TEST_ASSERT_FALSE(lander_tick(&g, t + 50) & LANDER_EV_EMPTY);
}

static void test_rotation_steps_repeats_while_held_and_stops_at_90(void) {
  uint32_t t = launch_coasting(0);
  place(32, 10, 0, 0, 0);
  memset(g.ground, 31, sizeof(g.ground));  // a deep crater: it falls for seconds without landing
  g.fuel = 0;  // keep it simple: no engine
  lander_press(&g, BTN_RIGHT, t);
  TEST_ASSERT_EQUAL_INT(1, g.angle);
  lander_set_held(&g, BTN_RIGHT, 0, t);  // the real pad says it's still down
  lander_tick(&g, t + LANDER_ROT_DELAY_MS - 1);
  TEST_ASSERT_EQUAL_INT(1, g.angle);
  lander_tick(&g, t + LANDER_ROT_DELAY_MS);
  TEST_ASSERT_EQUAL_INT(2, g.angle);
  lander_tick(&g, t + LANDER_ROT_DELAY_MS + LANDER_ROT_REPEAT_MS);
  TEST_ASSERT_EQUAL_INT(3, g.angle);
  for (int k = 2; k < 10; k++) lander_tick(&g, t + LANDER_ROT_DELAY_MS + k * LANDER_ROT_REPEAT_MS);
  TEST_ASSERT_EQUAL_INT(LANDER_ANGLE_MAX, g.angle);
  // keyboard: a press, no hold → one step, no repeat
  lander_set_held(&g, 0, 0, t + 2000);
  lander_press(&g, BTN_LEFT, t + 2000);
  lander_set_held(&g, 0, 0, t + 2000);
  lander_tick(&g, t + 3000);
  TEST_ASSERT_EQUAL_INT(LANDER_ANGLE_MAX - 1, g.angle);
  // the left stick has no press event: its first push rotates
  lander_set_held(&g, 0, -1, t + 3000);
  TEST_ASSERT_EQUAL_INT(LANDER_ANGLE_MAX - 2, g.angle);
}

static void test_tilted_engine_pushes_sideways(void) {
  uint32_t t = launch_coasting(0);
  place(32, 10, 0, 0, 2);
  lander_set_held(&g, BTN_CROSS, 0, t);
  lander_tick(&g, t);
  TEST_ASSERT_TRUE(g.vx > 0);  // leaning right → pushed right
  TEST_ASSERT_TRUE(g.vy < 0);
}

static void test_safe_touchdown_on_a_pad_lands_and_scores(void) {
  uint32_t t = launch_coasting(5000);
  int i = wide_pad();
  over_pad(i, LANDER_SAFE_VX, LANDER_SAFE_VY, LANDER_SAFE_ANGLE);  // exactly at every limit
  int ev = lander_tick(&g, t);
  TEST_ASSERT_TRUE(ev & LANDER_EV_LANDED);
  TEST_ASSERT_EQUAL(LANDER_LANDED, g.state);
  TEST_ASSERT_EQUAL_INT(i, g.landed_pad);
  TEST_ASSERT_EQUAL_INT(50 * g.pads[i].mult + 100, g.score);  // full tank bonus
  TEST_ASSERT_EQUAL_INT(g.pads[i].y - 3, g.y >> 16);           // feet on the pad
  TEST_ASSERT_EQUAL_INT(0, g.angle);
  TEST_ASSERT_EQUAL_INT(LANDER_SHIPS, g.ships);
  TEST_ASSERT_EQUAL_INT(g.score, g.best);
}

static void crash_case(int32_t vx, int32_t vy, int angle) {
  setUp();
  uint32_t t = launch_coasting(0);
  over_pad(wide_pad(), vx, vy, angle);
  int ev = lander_tick(&g, t);
  TEST_ASSERT_TRUE(ev & LANDER_EV_CRASHED);
  TEST_ASSERT_EQUAL(LANDER_CRASHED, g.state);
  TEST_ASSERT_EQUAL_INT(LANDER_SHIPS - 1, g.ships);
  TEST_ASSERT_EQUAL_INT(0, g.score);
}

static void test_too_fast_or_tilted_is_a_crash(void) {
  crash_case(0, LANDER_SAFE_VY + 1, 0);       // down too fast
  crash_case(LANDER_SAFE_VX + 1, 1000, 0);    // sideways too fast
  crash_case(-LANDER_SAFE_VX - 1, 1000, 0);
  crash_case(0, 1000, LANDER_SAFE_ANGLE + 1); // tilted
  crash_case(0, 1000, -LANDER_SAFE_ANGLE - 1);
}

static void test_missing_the_pad_is_a_crash(void) {
  uint32_t t = launch_coasting(0);
  const lander_pad_t* p = &g.pads[wide_pad()];
  place(p->x0 + 1, p->y - 3, 0, 1000 - LANDER_GRAVITY, 0);  // left foot hangs off the edge
  TEST_ASSERT_EQUAL_INT(-1, lander_pad_at(&g, p->x0 + 1));
  lander_tick(&g, t);
  TEST_ASSERT_EQUAL(LANDER_CRASHED, g.state);
  // and on rock
  setUp();
  t = launch_coasting(0);
  int x = 0;
  while (lander_pad_at(&g, x) >= 0 || x < 3) x++;
  place(x, g.ground[x], 0, 0, 0);
  lander_tick(&g, t);
  TEST_ASSERT_EQUAL(LANDER_CRASHED, g.state);
  TEST_ASSERT_EQUAL_INT(x, g.crash_x);
}

static void test_pad_detection_and_narrow_pads_pay_more(void) {
  TEST_ASSERT_EQUAL_INT(1, lander_pad_mult(11));
  TEST_ASSERT_EQUAL_INT(2, lander_pad_mult(9));
  TEST_ASSERT_EQUAL_INT(3, lander_pad_mult(7));
  TEST_ASSERT_EQUAL_INT(4, lander_pad_mult(5));
  const lander_pad_t* p = &g.pads[0];
  TEST_ASSERT_EQUAL_INT(0, lander_pad_at(&g, p->x0 + 2));          // both feet on the left edge
  TEST_ASSERT_EQUAL_INT(0, lander_pad_at(&g, p->x0 + p->w - 3));   // …and the right edge
  TEST_ASSERT_EQUAL_INT(-1, lander_pad_at(&g, p->x0 + p->w - 2));  // a foot over the side
  int scores[2];
  for (int i = 0; i < 2; i++) {
    setUp();
    uint32_t t = launch_coasting(0);
    over_pad(i, 0, 1000, 0);
    lander_tick(&g, t);
    TEST_ASSERT_EQUAL(LANDER_LANDED, g.state);
    scores[i] = g.score;
  }
  int narrow = 1 - wide_pad();
  TEST_ASSERT_TRUE(scores[narrow] > scores[1 - narrow]);
}

static uint32_t land_now(uint32_t t) {
  launch_coasting(t);
  over_pad(wide_pad(), 0, 1000, 0);
  lander_tick(&g, t);
  TEST_ASSERT_EQUAL(LANDER_LANDED, g.state);
  return t;
}

static void test_next_level_after_the_guard_is_harder(void) {
  uint32_t t = land_now(1000);
  int score = g.score;
  TEST_ASSERT_TRUE(lander_press(&g, BTN_CROSS, t + LANDER_GUARD_MS - 1));  // mashing: swallowed
  TEST_ASSERT_EQUAL(LANDER_LANDED, g.state);
  lander_press(&g, BTN_CROSS, t + LANDER_GUARD_MS);
  TEST_ASSERT_EQUAL(LANDER_READY, g.state);
  TEST_ASSERT_EQUAL_INT(2, g.level);
  TEST_ASSERT_EQUAL_INT(score, g.score);
  TEST_ASSERT_EQUAL_INT(360, g.fuel);
  TEST_ASSERT_EQUAL_INT(9, g.pads[wide_pad()].w);
  TEST_ASSERT_EQUAL_INT(6, g.pads[1 - wide_pad()].w);
  TEST_ASSERT_EQUAL_INT32(0, g.wind);
  t = land_now(t + 5000);
  lander_press(&g, BTN_CROSS, t + LANDER_GUARD_MS);
  TEST_ASSERT_EQUAL_INT(3, g.level);
  TEST_ASSERT_TRUE(g.wind != 0);  // wind from level 3
  for (int k = 0; k < 10; k++) {
    t = land_now(t + 5000);
    lander_press(&g, BTN_CROSS, t + LANDER_GUARD_MS);
  }
  TEST_ASSERT_EQUAL_INT(13, g.level);
  TEST_ASSERT_EQUAL_INT(160, g.fuel);  // fuel floor
  TEST_ASSERT_EQUAL_INT(5, g.pads[1 - wide_pad()].w);
  TEST_ASSERT_TRUE(g.wind == 48 || g.wind == -48);
}

static void crash_now(uint32_t t) {
  launch_coasting(t);
  over_pad(wide_pad(), 0, LANDER_SAFE_VY * 2, 0);
  lander_tick(&g, t);
  TEST_ASSERT_EQUAL(LANDER_CRASHED, g.state);
}

static void test_crash_retries_the_same_moon_until_the_ships_run_out(void) {
  uint8_t ground[LANDER_W];
  memcpy(ground, g.ground, sizeof(ground));
  g.best = 900;
  crash_now(1000);
  TEST_ASSERT_TRUE(lander_press(&g, BTN_CROSS, 1000 + LANDER_GUARD_MS - 1));
  TEST_ASSERT_EQUAL(LANDER_CRASHED, g.state);  // guard
  lander_press(&g, BTN_CROSS, 1000 + LANDER_GUARD_MS);
  TEST_ASSERT_EQUAL(LANDER_READY, g.state);
  TEST_ASSERT_EQUAL_INT(1, g.level);
  TEST_ASSERT_EQUAL_INT(2, g.ships);
  TEST_ASSERT_EQUAL_MEMORY(ground, g.ground, sizeof(ground));  // same level again
  TEST_ASSERT_EQUAL_INT(400, g.fuel);                           // with a full tank
  crash_now(5000);
  lander_press(&g, BTN_CROSS, 6000);
  crash_now(9000);
  TEST_ASSERT_EQUAL_INT(0, g.ships);  // game over
  lander_press(&g, BTN_CROSS, 10000);
  TEST_ASSERT_EQUAL(LANDER_READY, g.state);
  TEST_ASSERT_EQUAL_INT(LANDER_SHIPS, g.ships);
  TEST_ASSERT_EQUAL_INT(1, g.level);
  TEST_ASSERT_EQUAL_INT(900, g.best);  // best kept across games
}

static void test_options_pauses_and_resumes_without_catching_up(void) {
  uint32_t t = launch_coasting(0);
  place(32, 10, 0, 0, 0);
  lander_tick(&g, t);
  TEST_ASSERT_TRUE(lander_press(&g, BTN_OPTIONS, t + 10));
  TEST_ASSERT_EQUAL(LANDER_PAUSED, g.state);
  int32_t y = g.y;
  uint32_t steps = g.steps;
  TEST_ASSERT_EQUAL_INT(0, lander_tick(&g, t + 10000));
  TEST_ASSERT_EQUAL_INT32(y, g.y);
  TEST_ASSERT_FALSE(lander_press(&g, BTN_CROSS, t + 10000));  // no burning while paused
  TEST_ASSERT_FALSE(lander_press(&g, BTN_RIGHT, t + 10000));
  TEST_ASSERT_EQUAL_INT(0, g.angle);
  lander_press(&g, BTN_OPTIONS, t + 20000);
  TEST_ASSERT_EQUAL(LANDER_PLAYING, g.state);
  lander_tick(&g, t + 20000);
  TEST_ASSERT_EQUAL_UINT32(steps + 1, g.steps);  // one step, not 800 catching up
  // OPTIONS on the READY / result screens does nothing
  setUp();
  lander_press(&g, BTN_OPTIONS, 0);
  TEST_ASSERT_EQUAL(LANDER_READY, g.state);
}

static void test_wraps_sideways_and_stays_under_the_bar(void) {
  uint32_t t = launch_coasting(0);
  place(63, 10, 2 * LANDER_ONE, -3 * LANDER_ONE, 0);
  g.ground[0] = g.ground[1] = g.ground[2] = g.ground[63] = g.ground[62] = 30;
  lander_tick(&g, t);
  TEST_ASSERT_EQUAL_INT(1, (g.x + LANDER_ONE / 2) >> 16);  // 63 + 2 → 1
  TEST_ASSERT_EQUAL_INT(LANDER_FIELD_Y + 2, g.y >> 16);     // the beacon stays below the bar
  TEST_ASSERT_TRUE(g.vy >= 0);
}

static bool pink_bang(void) {
  rgb_t c = fb_get(&fb, 61, 1);
  return c.r == 255 && c.g == 60 && c.b == 200;
}

static void test_bang_blinks_when_a_claude_prompt_waits(void) {
  lander_render(&g, &fb, 300, true, PS);  // (300/300) % 2 == 1: on
  TEST_ASSERT_TRUE(pink_bang());
  fb_clear(&fb);
  lander_render(&g, &fb, 600, true, PS);  // blink off
  TEST_ASSERT_FALSE(pink_bang());
  fb_clear(&fb);
  lander_render(&g, &fb, 300, false, PS);
  TEST_ASSERT_FALSE(pink_bang());
}

// ---------------------------------------------------------------- goldens (look: tools/tb.py png --scale 8)

static void test_golden_ready(void) {
  lander_render(&g, &fb, 0, false, PS);
  golden_check(&fb, "lander_ready");
  fb_clear(&fb);
  lander_render(&g, &fb, 0, false, (lander_labels_t){.kind = PAD_KIND_SWITCH_PRO, .layout = FACE_CONFIRM_RIGHT});
  golden_check(&fb, "lander_ready_switch");  // A instead of ✕
}

static void test_golden_flight(void) {
  uint32_t t = 1000;
  lander_press(&g, BTN_CROSS, t);
  lander_press(&g, BTN_RIGHT, t);
  for (int k = 0; k < 40; k++) {
    t += 25;
    lander_set_held(&g, k < 12 ? BTN_CROSS : 0, 0, t);
    lander_tick(&g, t);
  }
  lander_set_held(&g, BTN_CROSS, 0, t);
  lander_tick(&g, t += 25);
  TEST_ASSERT_EQUAL(LANDER_PLAYING, g.state);
  lander_render(&g, &fb, t + 75, true, PS);  // the "!" blinks on (Claude needs you)
  golden_check(&fb, "lander_flight");
}

static void test_golden_landed(void) {
  uint32_t t = land_now(1000);
  lander_render(&g, &fb, t + LANDER_GUARD_MS, false, PS);
  golden_check(&fb, "lander_landed");
}

static void test_golden_crashed(void) {
  crash_now(1000);
  lander_render(&g, &fb, 1000 + 300, false, PS);  // the explosion
  golden_check(&fb, "lander_explosion");
  fb_clear(&fb);
  lander_render(&g, &fb, 1000 + LANDER_GUARD_MS, false, PS);
  golden_check(&fb, "lander_crashed");
}

static void test_golden_paused(void) {
  uint32_t t = launch_coasting(0);
  lander_tick(&g, t + 400);
  lander_press(&g, BTN_OPTIONS, t + 400);
  lander_render(&g, &fb, t + 400, false, PS);
  golden_check(&fb, "lander_paused");
}

int main(int argc, char** argv) {
  (void)argc;
  (void)argv;
  UNITY_BEGIN();
  RUN_TEST(test_new_game_is_level_one_ready_with_three_ships);
  RUN_TEST(test_terrain_is_deterministic_per_seed_and_pads_are_flat);
  RUN_TEST(test_same_seed_and_inputs_fly_the_same);
  RUN_TEST(test_gravity_steps_every_25ms_from_the_clock);
  RUN_TEST(test_holding_thrust_burns_one_fuel_per_step_and_climbs);
  RUN_TEST(test_a_press_without_release_info_pulses_the_engine);
  RUN_TEST(test_no_fuel_no_thrust_and_one_empty_event);
  RUN_TEST(test_rotation_steps_repeats_while_held_and_stops_at_90);
  RUN_TEST(test_tilted_engine_pushes_sideways);
  RUN_TEST(test_safe_touchdown_on_a_pad_lands_and_scores);
  RUN_TEST(test_too_fast_or_tilted_is_a_crash);
  RUN_TEST(test_missing_the_pad_is_a_crash);
  RUN_TEST(test_pad_detection_and_narrow_pads_pay_more);
  RUN_TEST(test_next_level_after_the_guard_is_harder);
  RUN_TEST(test_crash_retries_the_same_moon_until_the_ships_run_out);
  RUN_TEST(test_options_pauses_and_resumes_without_catching_up);
  RUN_TEST(test_wraps_sideways_and_stays_under_the_bar);
  RUN_TEST(test_bang_blinks_when_a_claude_prompt_waits);
  RUN_TEST(test_golden_ready);
  RUN_TEST(test_golden_flight);
  RUN_TEST(test_golden_landed);
  RUN_TEST(test_golden_crashed);
  RUN_TEST(test_golden_paused);
  return UNITY_END();
}
