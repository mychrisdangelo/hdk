// WISP (core/wisp.c): the cave flyer on its own — the cave is always passable, determinism, rising / sinking
// (held, pulsed, analog R2), crashing, motes, the score, speed-up and narrowing, pause, the restart guard, best,
// goldens of title / play / game over (PS and Switch), and a cost check. How the app opens / pauses it: test_app.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unity.h>

#include "../golden.h"
#include "core/wisp.h"

static wisp_t g, g2;
static fb_t fb, fb2;
static uint32_t t;
static const wisp_labels_t PS = {.kind = PAD_KIND_DUALSENSE, .layout = FACE_CONFIRM_BOTTOM};
static const wisp_labels_t SWITCH = {.kind = PAD_KIND_SWITCH_PRO, .layout = FACE_CONFIRM_RIGHT};

void setUp(void) {
  memset(&g, 0, sizeof(g));
  wisp_reset(&g, 1234);
  fb_clear(&fb);
  t = 1000;
}
void tearDown(void) {}

static int step_held(uint32_t held, int r2) {
  wisp_set_held(&g, held, r2, t);
  int ev = wisp_tick(&g, t);
  t += WISP_TICK_MS;
  return ev;
}

static void start(void) {
  TEST_ASSERT_TRUE(wisp_press(&g, BTN_CROSS, t));
  TEST_ASSERT_EQUAL(WISP_PLAYING, g.state);
}

// An autopilot: aim for the middle of the passage a few columns ahead (what a good player does).
static uint32_t autopilot(const wisp_t* w) {
  // aim through the overlap of the openings a few columns ahead (sees spikes coming), like a player would
  uint32_t c0 = wisp_col(w) + WISP_X;
  int lo = WISP_FIELD_Y, hi = 31;
  for (uint32_t c = c0 + 1; c <= c0 + 7; c++) {
    int top = -1, bot = -1;
    for (int r = WISP_FIELD_Y; r < 32; r++)
      if (wisp_open(w, c, r)) {
        if (top < 0) top = r;
        bot = r;
      }
    int nlo = top > lo ? top : lo, nhi = bot < hi ? bot : hi;
    if (nhi - nlo + 1 < 3) break;  // no common lane further out: steer for what we have
    lo = nlo;
    hi = nhi;
  }
  int target = ((lo + hi) / 2) << 8;  // the wisp's top row (it's 2 tall), Q8
  int32_t ahead = w->y + w->vy * 8;  // where it'll be in 8 steps at this speed
  return ahead > target ? BTN_CROSS : 0;
}

static void test_the_cave_is_always_passable_and_inside_the_field(void) {
  // generate a long way in and check every column + the step between columns
  for (uint32_t seed = 1; seed <= 20; seed++) {
    wisp_reset(&g, seed * 7919u);
    int ptop = -1, pbot = -1;
    for (uint32_t c = 0; c < 3000; c++) {
      g.scroll_q = c << 8;  // as if we flew there: generate ahead, then look at column c
      wisp_fill(&g);
      int top = -1, bot = -1;
      for (int r = WISP_FIELD_Y; r < 32; r++)
        if (wisp_open(&g, c, r)) {
          if (top < 0) top = r;
          bot = r;
        }
      TEST_ASSERT_TRUE_MESSAGE(top >= WISP_FIELD_Y, "a column with no opening");
      for (int r = top; r <= bot; r++) TEST_ASSERT_TRUE_MESSAGE(wisp_open(&g, c, r), "one opening per column");
      TEST_ASSERT_TRUE_MESSAGE(bot - top + 1 >= WISP_PASS_MIN, "too tight");
      if (ptop >= 0) {  // the 2-tall wisp can get from the last column's opening into this one
        int lo = top > ptop ? top : ptop, hi = bot < pbot ? bot : pbot;
        TEST_ASSERT_TRUE_MESSAGE(hi - lo + 1 >= 2, "consecutive openings don't overlap by 2 rows");
      }
      ptop = top;
      pbot = bot;
    }
  }
}

static void test_difficulty_ramps_speed_and_narrows(void) {
  TEST_ASSERT_EQUAL_INT(WISP_GAP0, wisp_gap_for(0));
  TEST_ASSERT_TRUE(wisp_gap_for(600) < WISP_GAP0);
  TEST_ASSERT_EQUAL_INT(WISP_GAP_MIN, wisp_gap_for(100000));
  TEST_ASSERT_EQUAL_INT(WISP_SPEED0, wisp_speed_for(0));
  TEST_ASSERT_TRUE(wisp_speed_for(700) > WISP_SPEED0);
  TEST_ASSERT_EQUAL_INT(WISP_SPEED_MAX, wisp_speed_for(100000));
}

static void test_title_waits_then_cross_starts(void) {
  TEST_ASSERT_EQUAL(WISP_TITLE, g.state);
  for (int i = 0; i < 40; i++) TEST_ASSERT_EQUAL_INT(0, step_held(0, 0));
  TEST_ASSERT_EQUAL_UINT32(0, g.scroll_q);  // nothing moves on the title
  TEST_ASSERT_FALSE(wisp_press(&g, BTN_LEFT, t));
  start();
  TEST_ASSERT_TRUE(step_held(0, 0) & WISP_EV_START);
  TEST_ASSERT_TRUE(g.scroll_q > 0);
}

static void test_holding_rises_letting_go_sinks(void) {
  start();
  int32_t y0 = g.y;
  for (int i = 0; i < 10; i++) step_held(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(g.y < y0);
  TEST_ASSERT_TRUE(g.vy < 0);
  int32_t y1 = g.y;
  for (int i = 0; i < 14; i++) step_held(0, 0);
  TEST_ASSERT_TRUE(g.vy > 0);
  TEST_ASSERT_TRUE(g.y > y1 - 2 * 256);
  TEST_ASSERT_TRUE(g.vy <= WISP_VMAX);
}

static void test_analog_r2_thrusts_in_proportion(void) {
  wisp_t a;
  start();
  for (int i = 0; i < 10; i++) step_held(BTN_CROSS, 0);  // past the start press's burst, a real button up…
  step_held(0, 0);                                          // …so the pulse is gone
  a = g;
  for (int i = 0; i < 8; i++) step_held(0, PAD_TRIGGER_MAX);
  int32_t full = g.vy;
  g = a;
  t -= 8 * WISP_TICK_MS;
  for (int i = 0; i < 8; i++) step_held(0, PAD_TRIGGER_MAX / 2);
  int32_t half = g.vy;
  g = a;
  t -= 8 * WISP_TICK_MS;
  for (int i = 0; i < 8; i++) step_held(0, 20);  // resting on the trigger: dead zone
  int32_t none = g.vy;
  TEST_ASSERT_TRUE(full < half);
  TEST_ASSERT_TRUE(half < none);
  TEST_ASSERT_EQUAL_INT(a.vy + 8 * WISP_GRAVITY, none);
}

static void test_a_keyboard_press_is_a_short_burst_and_a_release_ends_it(void) {
  start();  // the starting press is a pulse too
  int ticks = 0;
  while (g.thrusting || ticks == 0) {
    step_held(0, 0);
    if (++ticks > 40) break;
  }
  TEST_ASSERT_EQUAL_INT((WISP_PULSE_MS + WISP_TICK_MS - 1) / WISP_TICK_MS + 1, ticks);  // burst steps + the first calm one
  // a real controller: held then released ends the pulse at once
  wisp_press(&g, BTN_CROSS, t);
  step_held(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(g.thrusting);
  step_held(0, 0);
  TEST_ASSERT_FALSE(g.thrusting);
}

static void test_doing_nothing_crashes_into_the_floor(void) {
  start();
  int ev = 0, n = 0;
  while (!(ev & WISP_EV_CRASH) && n++ < 400) ev = step_held(0, 0);
  TEST_ASSERT_TRUE(ev & WISP_EV_CRASH);
  TEST_ASSERT_EQUAL(WISP_OVER, g.state);
  TEST_ASSERT_TRUE(g.crash_row >= 20);  // went down
  TEST_ASSERT_TRUE(g.new_best || g.score == 0);
}

static void test_the_autopilot_flies_far_collects_motes_and_scores(void) {
  start();
  int motes = 0;
  for (int i = 0; i < 40 * 60 && g.state == WISP_PLAYING; i++)
    if (step_held(autopilot(&g), 0) & WISP_EV_MOTE) motes++;
  char msg[80];
  snprintf(msg, sizeof(msg), "flew to column %u, %d motes, score %d", (unsigned)wisp_col(&g), motes, g.score);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE_MESSAGE(wisp_col(&g) > 600, msg);  // past the spikes and well into the narrowing (≈35 s+)
  TEST_ASSERT_TRUE(motes > 3);
  TEST_ASSERT_EQUAL_INT((int)(wisp_col(&g) / WISP_COLS_PER_POINT) + motes * WISP_MOTE_POINTS, g.score);
  TEST_ASSERT_TRUE(g.speed > WISP_SPEED0);
}

static void test_same_seed_same_inputs_same_run(void) {
  start();
  wisp_t a = g;
  uint32_t t0 = t;
  for (int i = 0; i < 600; i++) step_held((i / 7) % 3 ? 0 : BTN_CROSS, 0);
  wisp_t r1 = g;
  g = a;
  t = t0;
  for (int i = 0; i < 600; i++) step_held((i / 7) % 3 ? 0 : BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_MEMORY(&r1, &g, sizeof(g));
}

static void test_options_pauses_and_resumes_without_catching_up(void) {
  start();
  for (int i = 0; i < 10; i++) step_held(BTN_CROSS, 0);
  wisp_press(&g, BTN_OPTIONS, t);
  TEST_ASSERT_EQUAL(WISP_PAUSED, g.state);
  uint32_t q = g.scroll_q;
  t += 60000;
  step_held(0, 0);
  TEST_ASSERT_EQUAL_UINT32(q, g.scroll_q);
  TEST_ASSERT_FALSE(wisp_press(&g, BTN_CROSS, t));  // ✕ doesn't resume: OPTIONS does
  wisp_press(&g, BTN_OPTIONS, t);
  TEST_ASSERT_EQUAL(WISP_PLAYING, g.state);
  step_held(0, 0);
  TEST_ASSERT_TRUE(g.scroll_q - q < 4 * 256);  // one step, not a minute of cave
}

static void test_restart_guard_then_again_keeps_the_best(void) {
  start();
  for (int i = 0; i < 400 && g.state == WISP_PLAYING; i++) step_held(autopilot(&g), 0);
  for (int i = 0; i < 400 && g.state == WISP_PLAYING; i++) step_held(0, 0);  // then let it fall
  TEST_ASSERT_EQUAL(WISP_OVER, g.state);
  int best = g.best;
  TEST_ASSERT_TRUE(best > 0);
  TEST_ASSERT_TRUE(wisp_press(&g, BTN_CROSS, g.ended_at + 100));  // mashing: swallowed
  TEST_ASSERT_EQUAL(WISP_OVER, g.state);
  t = g.ended_at + WISP_GUARD_MS;
  TEST_ASSERT_TRUE(wisp_press(&g, BTN_CROSS, t));
  TEST_ASSERT_EQUAL(WISP_PLAYING, g.state);  // straight into a new run
  TEST_ASSERT_EQUAL_INT(0, g.score);
  TEST_ASSERT_EQUAL_INT(best, g.best);
}

static void test_goldens_title_play_over_and_switch_labels(void) {
  wisp_render(&g, &fb, t, false, PS);
  golden_check(&fb, "wisp_title");
  start();
  for (int i = 0; i < 40 * 12 && g.state == WISP_PLAYING; i++) step_held(autopilot(&g), 0);
  TEST_ASSERT_EQUAL(WISP_PLAYING, g.state);
  wisp_render(&g, &fb, t, false, PS);
  golden_check(&fb, "wisp_play");
  wisp_render(&g, &fb, (t / 600) * 600 + 300, true, PS);  // Claude needs you: the "!" (its lit half)
  golden_check(&fb, "wisp_play_bang");
  for (int i = 0; i < 400 && g.state == WISP_PLAYING; i++) step_held(0, 0);
  wisp_render(&g, &fb, g.ended_at + 140, false, PS);
  golden_check(&fb, "wisp_crash_burst");
  wisp_render(&g, &fb, g.ended_at + WISP_GUARD_MS, false, PS);
  golden_check(&fb, "wisp_over_new_best");
  wisp_render(&g, &fb, g.ended_at + WISP_GUARD_MS, false, SWITCH);
  golden_check(&fb, "wisp_over_new_best_switch");  // A AGAIN
  t = g.ended_at + WISP_GUARD_MS;
  wisp_press(&g, BTN_CROSS, t);
  for (int i = 0; i < 200 && g.state == WISP_PLAYING; i++) step_held(0, 0);  // a worse run
  wisp_render(&g, &fb, g.ended_at + WISP_GUARD_MS, false, PS);
  golden_check(&fb, "wisp_over");
  wisp_reset(&g, 99);
  wisp_render(&g, &fb, t, false, SWITCH);
  golden_check(&fb, "wisp_title_best_switch");
}

static void test_a_frame_and_a_step_are_cheap(void) {
  start();
  for (int i = 0; i < 400 && g.state == WISP_PLAYING; i++) step_held(autopilot(&g), 0);
  clock_t c0 = clock();
  for (int i = 0; i < 2000; i++) wisp_render(&g, &fb2, t + (uint32_t)i * 25, true, PS);
  double ms = (double)(clock() - c0) * 1000.0 / CLOCKS_PER_SEC / 2000;
  char msg[64];
  snprintf(msg, sizeof(msg), "%.4f ms per frame on the host", ms);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE_MESSAGE(ms < 0.5, msg);  // the device is ~10-20x slower and has 25 ms
  g2 = g;
  c0 = clock();
  for (int i = 0; i < 20000 && g2.state == WISP_PLAYING; i++) {
    wisp_set_held(&g2, autopilot(&g2), 0, t);
    wisp_tick(&g2, t);
    t += WISP_TICK_MS;
  }
  ms = (double)(clock() - c0) * 1000.0 / CLOCKS_PER_SEC / 20000;
  snprintf(msg, sizeof(msg), "%.5f ms per physics step on the host", ms);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE_MESSAGE(ms < 0.05, msg);
}

static void test_state_is_small(void) {
  char msg[48];
  snprintf(msg, sizeof(msg), "wisp_t is %u bytes", (unsigned)sizeof(wisp_t));
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE(sizeof(wisp_t) <= 512);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_the_cave_is_always_passable_and_inside_the_field);
  RUN_TEST(test_difficulty_ramps_speed_and_narrows);
  RUN_TEST(test_title_waits_then_cross_starts);
  RUN_TEST(test_holding_rises_letting_go_sinks);
  RUN_TEST(test_analog_r2_thrusts_in_proportion);
  RUN_TEST(test_a_keyboard_press_is_a_short_burst_and_a_release_ends_it);
  RUN_TEST(test_doing_nothing_crashes_into_the_floor);
  RUN_TEST(test_the_autopilot_flies_far_collects_motes_and_scores);
  RUN_TEST(test_same_seed_same_inputs_same_run);
  RUN_TEST(test_options_pauses_and_resumes_without_catching_up);
  RUN_TEST(test_restart_guard_then_again_keeps_the_best);
  RUN_TEST(test_goldens_title_play_over_and_switch_labels);
  RUN_TEST(test_a_frame_and_a_step_are_cheap);
  RUN_TEST(test_state_is_small);
  return UNITY_END();
}
