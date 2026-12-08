// HOCKEY (core/puck.c): paddles stay in their halves, the puck bounces off the boards and paddles (a swinging
// paddle hits harder), goals only through the mouths, scoring to PUCK_WIN, the computer as player 2, pause,
// restart guard, determinism, goldens. How the app routes player 2: test_app.
#include <string.h>
#include <unity.h>

#include "../golden.h"
#include "core/puck.h"

static puck_t g;
static fb_t fb;
static uint32_t t;
#define Q PUCK_Q

void setUp(void) {
  memset(&g, 0, sizeof(g));
  puck_reset(&g, 99);
  fb_clear(&fb);
  t = 1000;
}
void tearDown(void) {}

static int run(int n) {
  int ev = 0;
  for (int i = 0; i < n; i++) ev |= puck_tick(&g, t += PUCK_TICK_MS);
  return ev;
}

static void start(void) {
  TEST_ASSERT_TRUE(puck_press(&g, 0, BTN_CROSS, t));
  puck_set_cpu(&g, false);
  run(1);
}

static void test_cross_starts_from_either_player(void) {
  TEST_ASSERT_FALSE(puck_press(&g, 1, BTN_CIRCLE, t));
  TEST_ASSERT_TRUE(puck_press(&g, 1, BTN_CROSS, t));
  TEST_ASSERT_EQUAL(PUCK_PLAYING, g.state);
}

static void test_paddles_stay_in_their_own_half(void) {
  start();
  puck_set_input(&g, 0, BTN_RIGHT, 0, 0);
  puck_set_input(&g, 1, BTN_LEFT, 0, 0);
  run(80);
  TEST_ASSERT_TRUE(g.pad[0].x <= (31 - PUCK_PADDLE_R) * Q);
  TEST_ASSERT_TRUE(g.pad[1].x >= (32 + PUCK_PADDLE_R) * Q);
  puck_set_input(&g, 0, BTN_UP, 0, 0);
  run(40);
  TEST_ASSERT_TRUE(g.pad[0].y >= (1 + PUCK_PADDLE_R) * Q);
}

static void test_the_stick_moves_a_paddle_proportionally(void) {
  start();
  int32_t x0 = g.pad[0].x;
  puck_set_input(&g, 0, 0, PAD_AXIS_MAX / 2, 0);  // half stick
  run(1);
  int32_t half = g.pad[0].x - x0;
  TEST_ASSERT_INT_WITHIN(8, PUCK_PADDLE_V / 2, half);
  puck_set_input(&g, 0, 0, PAD_AXIS_MAX / 16, 0);  // inside the dead zone
  x0 = g.pad[0].x;
  run(3);
  TEST_ASSERT_EQUAL_INT32(x0, g.pad[0].x);
}

static void test_the_puck_bounces_off_the_boards(void) {
  start();
  puck_place(&g, 20, 3, 0, -300);
  int ev = run(4);
  TEST_ASSERT_TRUE(ev & PUCK_EV_WALL);
  TEST_ASSERT_TRUE(g.puck.vy > 0);
  puck_place(&g, 20, 5, -400, 0);  // the left end, outside the goal mouth (12 steps away)
  ev = run(16);
  TEST_ASSERT_TRUE(g.puck.vx > 0);
  TEST_ASSERT_EQUAL_INT(0, g.score[1]);
}

static void test_a_still_paddle_bounces_the_puck_back(void) {
  start();
  puck_place_paddle(&g, 0, 20, 16);
  puck_place(&g, 27, 16, -300, 0);
  int ev = run(4);
  TEST_ASSERT_TRUE(ev & PUCK_EV_HIT1);
  TEST_ASSERT_TRUE(g.puck.vx > 0);
}

static void test_a_swinging_paddle_hits_harder(void) {
  start();
  puck_place_paddle(&g, 0, 14, 16);
  puck_place(&g, 19, 16, 0, 0);
  puck_set_input(&g, 0, BTN_RIGHT, 0, 0);  // swing into it
  run(3);
  int32_t smash = g.puck.vx;
  setUp();
  start();
  puck_place_paddle(&g, 0, 14, 16);
  puck_place(&g, 19, 16, -200, 0);  // it drifts into a still paddle
  run(3);
  TEST_ASSERT_TRUE(smash > 0 && g.puck.vx > 0);
  TEST_ASSERT_TRUE(smash > g.puck.vx);
}

static void test_a_goal_only_through_the_mouth_and_it_serves_to_the_loser(void) {
  start();
  puck_place_paddle(&g, 0, 20, 4);  // out of the way
  puck_place(&g, 5, 16, -500, 0);
  int ev = run(10);
  TEST_ASSERT_TRUE(ev & PUCK_EV_GOAL2);
  TEST_ASSERT_EQUAL_INT(1, g.score[1]);
  TEST_ASSERT_TRUE(g.puck.x < 32 * Q);  // waits in player 1's half
  int32_t x = g.puck.x;
  run(10);  // frozen while serving
  TEST_ASSERT_EQUAL_INT32(x, g.puck.x);
}

static void test_first_to_seven_wins_and_restart_waits(void) {
  start();
  g.score[0] = PUCK_WIN - 1;
  puck_place_paddle(&g, 1, 40, 4);
  puck_place(&g, 58, 16, 600, 0);
  int ev = run(10);
  TEST_ASSERT_TRUE(ev & PUCK_EV_OVER);
  TEST_ASSERT_EQUAL(PUCK_OVER, g.state);
  TEST_ASSERT_EQUAL_INT(0, g.winner);
  TEST_ASSERT_FALSE(puck_press(&g, 1, BTN_CROSS, t + 100));  // a mashed button doesn't restart
  TEST_ASSERT_TRUE(puck_press(&g, 1, BTN_CROSS, t + PUCK_GUARD_MS));
  TEST_ASSERT_EQUAL_INT(0, g.score[0]);
}

static void test_options_pauses_and_nothing_moves(void) {
  start();
  puck_place(&g, 20, 16, 200, 100);
  TEST_ASSERT_TRUE(puck_press(&g, 1, BTN_OPTIONS, t));
  int32_t x = g.puck.x;
  run(20);
  TEST_ASSERT_EQUAL_INT32(x, g.puck.x);
  TEST_ASSERT_TRUE(puck_press(&g, 0, BTN_OPTIONS, t));
  run(2);
  TEST_ASSERT_NOT_EQUAL(x, g.puck.x);
}

static void test_the_computer_defends_and_hits_back(void) {
  start();
  puck_set_cpu(&g, true);
  int hits2 = 0;
  for (int i = 0; i < 400 && g.state == PUCK_PLAYING; i++) hits2 += (puck_tick(&g, t += PUCK_TICK_MS) & PUCK_EV_HIT2) != 0;
  TEST_ASSERT_TRUE(hits2 >= 2);  // it keeps playing the puck back (player 1 stood still, guarding the goal)
}

static void test_same_seed_same_match(void) {
  puck_t a, b;
  memset(&a, 0, sizeof(a));
  memset(&b, 0, sizeof(b));
  puck_reset(&a, 7);
  puck_reset(&b, 7);
  puck_set_cpu(&a, true);
  puck_set_cpu(&b, true);
  puck_press(&a, 0, BTN_CROSS, 0);
  puck_press(&b, 0, BTN_CROSS, 0);
  for (uint32_t i = 1; i < 600; i++) {
    puck_tick(&a, i * PUCK_TICK_MS);
    puck_tick(&b, i * PUCK_TICK_MS);
  }
  TEST_ASSERT_EQUAL_MEMORY(&a, &b, sizeof(a));
}

static void test_goldens(void) {
  puck_set_cpu(&g, true);
  puck_render(&g, &fb, t, PAD_KIND_DUALSENSE, 0);
  golden_check(&fb, "puck_title");
  start();
  puck_place_paddle(&g, 0, 12, 18);
  puck_place_paddle(&g, 1, 50, 12);
  puck_place(&g, 24, 14, 300, -100);
  run(2);
  g.score[0] = 3;
  g.score[1] = 2;
  fb_clear(&fb);
  puck_render(&g, &fb, t, PAD_KIND_DUALSENSE, 0);
  golden_check(&fb, "puck_play");
  g.state = PUCK_OVER;
  g.winner = 1;
  g.score[0] = 4;
  g.score[1] = 7;
  g.ended_at = t - PUCK_GUARD_MS;
  fb_clear(&fb);
  puck_render(&g, &fb, t, PAD_KIND_SWITCH_PRO, 1);
  golden_check(&fb, "puck_over_switch");
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_cross_starts_from_either_player);
  RUN_TEST(test_paddles_stay_in_their_own_half);
  RUN_TEST(test_the_stick_moves_a_paddle_proportionally);
  RUN_TEST(test_the_puck_bounces_off_the_boards);
  RUN_TEST(test_a_still_paddle_bounces_the_puck_back);
  RUN_TEST(test_a_swinging_paddle_hits_harder);
  RUN_TEST(test_a_goal_only_through_the_mouth_and_it_serves_to_the_loser);
  RUN_TEST(test_first_to_seven_wins_and_restart_waits);
  RUN_TEST(test_options_pauses_and_nothing_moves);
  RUN_TEST(test_the_computer_defends_and_hits_back);
  RUN_TEST(test_same_seed_same_match);
  RUN_TEST(test_goldens);
  return UNITY_END();
}
