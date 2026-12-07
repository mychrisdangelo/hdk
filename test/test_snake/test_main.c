// SNAKE (core/snake.c): the game on its own — movement, timing, wrap, growth, crashes, restart, pause, render.
// How the app opens / pauses / ticks it: test_app.
#include <string.h>
#include <unity.h>

#include "core/snake.h"

static snake_t g;

void setUp(void) {
  memset(&g, 0, sizeof(g));
  snake_reset(&g, 1234);
  g.fx = 0;  // food out of the way (top-left corner) unless a test puts it somewhere
  g.fy = 0;
}
void tearDown(void) {}

static int hx(void) { return g.x[g.head]; }
static int hy(void) { return g.y[g.head]; }

// Start moving right at t and take one step.
static uint32_t go(uint32_t t) {
  TEST_ASSERT_TRUE(snake_press(&g, BTN_RIGHT, t));
  return t;
}

static void test_new_game_is_three_cells_heading_right(void) {
  TEST_ASSERT_EQUAL(SNAKE_READY, g.state);
  TEST_ASSERT_EQUAL_INT(3, g.len);
  TEST_ASSERT_EQUAL_INT(8, hx());
  TEST_ASSERT_EQUAL_INT(SNAKE_H / 2, hy());
  TEST_ASSERT_EQUAL_INT(0, snake_tick(&g, 100000));  // nothing moves before the first arrow
  TEST_ASSERT_EQUAL_INT(8, hx());
}

static void test_arrows_start_the_game_and_steps_follow_the_clock(void) {
  uint32_t t = go(1000);
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, g.state);
  snake_tick(&g, t);  // first step at once
  TEST_ASSERT_EQUAL_INT(9, hx());
  snake_tick(&g, t + 169);  // 170 ms per step at score 0
  TEST_ASSERT_EQUAL_INT(9, hx());
  snake_tick(&g, t + 170);
  TEST_ASSERT_EQUAL_INT(10, hx());
}

static void test_left_at_the_start_is_a_reversal_and_ignored(void) {
  TEST_ASSERT_FALSE(snake_press(&g, BTN_LEFT, 0));
  TEST_ASSERT_EQUAL(SNAKE_READY, g.state);
  TEST_ASSERT_TRUE(snake_press(&g, BTN_UP, 0));  // a turn is fine
  snake_tick(&g, 0);
  TEST_ASSERT_EQUAL_INT(8, hx());
  TEST_ASSERT_EQUAL_INT(SNAKE_H / 2 - 1, hy());
}

// Two quick presses within one step can't add up to a reversal: each is checked against the direction moved.
static void test_two_quick_turns_cannot_reverse_into_the_body(void) {
  uint32_t t = go(0);
  snake_tick(&g, t);
  TEST_ASSERT_TRUE(snake_press(&g, BTN_UP, t + 10));
  TEST_ASSERT_FALSE(snake_press(&g, BTN_LEFT, t + 20));  // still moving right: LEFT is a reversal
  snake_tick(&g, t + 170);
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, g.state);
  TEST_ASSERT_EQUAL_INT(SNAKE_H / 2 - 1, hy());
}

static void test_edges_wrap_around(void) {
  uint32_t t = go(0);
  for (int i = 0; i < SNAKE_W; i++) snake_tick(&g, t + 1000u * (uint32_t)i);  // a full lap
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, g.state);
  TEST_ASSERT_EQUAL_INT(8, hx());
  snake_press(&g, BTN_UP, t);
  t += 100000;
  for (int i = 0; i < SNAKE_H / 2 + 1; i++) snake_tick(&g, t + 1000u * (uint32_t)i);  // through the top edge
  TEST_ASSERT_EQUAL_INT(SNAKE_H - 1, hy());
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, g.state);
}

static void test_eating_scores_and_grows_by_two(void) {
  g.fx = 9;
  g.fy = (uint8_t)hy();
  uint32_t t = go(0);
  TEST_ASSERT_EQUAL_INT(1, snake_tick(&g, t));
  TEST_ASSERT_EQUAL_INT(1, g.score);
  TEST_ASSERT_EQUAL_INT(4, g.len);  // one cell on the bite, one on the next step
  g.fx = 0;
  g.fy = 0;
  TEST_ASSERT_EQUAL_INT(0, snake_tick(&g, t + 1000));
  TEST_ASSERT_EQUAL_INT(5, g.len);
  snake_tick(&g, t + 3000);
  TEST_ASSERT_EQUAL_INT(5, g.len);
}

static void test_food_is_never_placed_on_the_snake(void) {
  for (uint32_t seed = 1; seed < 200; seed++) {
    snake_reset(&g, seed);
    for (int i = 0; i < g.len; i++) {
      int k = (g.head - i + SNAKE_CELLS) % SNAKE_CELLS;
      TEST_ASSERT_FALSE(g.x[k] == g.fx && g.y[k] == g.fy);
    }
    TEST_ASSERT_TRUE(g.fx < SNAKE_W && g.fy < SNAKE_H);
  }
}

static void test_it_speeds_up_with_the_score_down_to_a_floor(void) {
  uint32_t t = go(0);
  g.score = 10;  // 170 - 50 = 120 ms
  snake_tick(&g, t);
  int x = hx();
  snake_tick(&g, t + 119);
  TEST_ASSERT_EQUAL_INT(x, hx());
  snake_tick(&g, t + 120);
  TEST_ASSERT_EQUAL_INT(x + 1, hx());
  g.score = 1000;  // floor 70 ms
  snake_tick(&g, t + 120 + 120);
  x = hx();
  snake_tick(&g, t + 240 + 69);
  TEST_ASSERT_EQUAL_INT(x, hx());
  snake_tick(&g, t + 240 + 70);
  TEST_ASSERT_EQUAL_INT(x + 1, hx());
}

// Moving into the cell the tail is leaving is fine; into the body is a crash.
static void test_chasing_your_own_tail_is_safe(void) {
  // a 4-cell snake turning a tight square: its head lands where its tail was
  g.fx = 9;
  g.fy = (uint8_t)hy();
  uint32_t t = go(0);
  snake_tick(&g, t);  // eat: len 4
  TEST_ASSERT_EQUAL_INT(4, g.len);
  g.grow = 0;  // stop growing: len stays 4
  g.fx = 0;
  g.fy = 0;
  snake_press(&g, BTN_DOWN, t); snake_tick(&g, t += 1000);
  snake_press(&g, BTN_LEFT, t); snake_tick(&g, t += 1000);
  snake_press(&g, BTN_UP, t);
  TEST_ASSERT_EQUAL_INT(0, snake_tick(&g, t += 1000));  // into the cell the tail just left
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, g.state);
}

static void test_crashing_into_the_body_ends_the_game_and_keeps_the_best(void) {
  g.best = 7;
  g.fx = 9;
  g.fy = (uint8_t)hy();
  uint32_t t = go(0);
  snake_tick(&g, t);
  g.fx = 0;  // new food out of the way
  g.fy = 0;
  snake_tick(&g, t += 1000);
  snake_tick(&g, t += 1000);  // len 5
  TEST_ASSERT_EQUAL_INT(5, g.len);
  snake_press(&g, BTN_DOWN, t); snake_tick(&g, t += 1000);
  snake_press(&g, BTN_LEFT, t); snake_tick(&g, t += 1000);
  snake_press(&g, BTN_UP, t);
  TEST_ASSERT_EQUAL_INT(-1, snake_tick(&g, t += 1000));
  TEST_ASSERT_EQUAL(SNAKE_DEAD, g.state);
  TEST_ASSERT_EQUAL_INT(7, g.best);  // score 1 < best 7
  TEST_ASSERT_EQUAL_INT(0, snake_tick(&g, t + 5000));  // dead snakes don't move
  TEST_ASSERT_FALSE(snake_press(&g, BTN_RIGHT, t + 5000));
}

static void test_restart_needs_a_moment_after_the_crash(void) {
  g.state = SNAKE_DEAD;
  g.died_at = 0xFFFFFF00u;  // also across the uptime wrap
  g.score = 4;
  TEST_ASSERT_TRUE(snake_press(&g, BTN_CROSS, 0xFFFFFF00u + 100));  // swallowed: panicked mash
  TEST_ASSERT_EQUAL(SNAKE_DEAD, g.state);
  TEST_ASSERT_TRUE(snake_press(&g, BTN_CROSS, 0xFFFFFF00u + 700));  // wrapped past 0
  TEST_ASSERT_EQUAL(SNAKE_READY, g.state);
  TEST_ASSERT_EQUAL_INT(0, g.score);
  TEST_ASSERT_EQUAL_INT(3, g.len);
}

static void test_cross_pauses_and_resumes(void) {
  uint32_t t = go(0);
  snake_tick(&g, t);
  int x = hx();
  TEST_ASSERT_TRUE(snake_press(&g, BTN_CROSS, t + 10));
  TEST_ASSERT_EQUAL(SNAKE_PAUSED, g.state);
  TEST_ASSERT_FALSE(snake_press(&g, BTN_DOWN, t + 20));  // no steering while paused
  snake_tick(&g, t + 10000);
  TEST_ASSERT_EQUAL_INT(x, hx());
  snake_press(&g, BTN_CROSS, t + 20000);
  TEST_ASSERT_EQUAL(SNAKE_PLAYING, g.state);
  snake_tick(&g, t + 20000);  // resumes at once, same direction
  TEST_ASSERT_EQUAL_INT(x + 1, hx());
  TEST_ASSERT_FALSE(snake_press(&g, BTN_TRIANGLE, t));  // other buttons: unused
  snake_reset(&g, 1);
  TEST_ASSERT_TRUE(snake_press(&g, BTN_CROSS, t));  // ✕ before the first arrow: harmless
  TEST_ASSERT_EQUAL(SNAKE_READY, g.state);
}

static bool lit(const fb_t* fb, int x, int y, rgb_t c) {
  rgb_t p = fb_get(fb, x, y);
  return p.r == c.r && p.g == c.g && p.b == c.b;
}

// A prompt waiting while you play: a blinking ! in the score bar (and HI moves left to make room).
static void test_render_shows_a_blinking_bang_while_a_prompt_waits(void) {
  fb_t a, b, c;
  snake_render(&g, &a, 300, false, 'X');
  snake_render(&g, &b, 300, true, 'X');   // blink on
  snake_render(&g, &c, 600, true, 'X');   // blink off
  bool bang_on = false, bang_off = false, none = false;
  for (int y = 1; y < 6; y++)
    for (int x = 59; x < 64; x++) {
      bang_on |= lit(&b, x, y, rgb(255, 60, 200));
      bang_off |= lit(&c, x, y, rgb(255, 60, 200));
      none |= lit(&a, x, y, rgb(255, 60, 200));
    }
  TEST_ASSERT_TRUE(bang_on);
  TEST_ASSERT_FALSE(bang_off);
  TEST_ASSERT_FALSE(none);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_new_game_is_three_cells_heading_right);
  RUN_TEST(test_arrows_start_the_game_and_steps_follow_the_clock);
  RUN_TEST(test_left_at_the_start_is_a_reversal_and_ignored);
  RUN_TEST(test_two_quick_turns_cannot_reverse_into_the_body);
  RUN_TEST(test_edges_wrap_around);
  RUN_TEST(test_eating_scores_and_grows_by_two);
  RUN_TEST(test_food_is_never_placed_on_the_snake);
  RUN_TEST(test_it_speeds_up_with_the_score_down_to_a_floor);
  RUN_TEST(test_chasing_your_own_tail_is_safe);
  RUN_TEST(test_crashing_into_the_body_ends_the_game_and_keeps_the_best);
  RUN_TEST(test_restart_needs_a_moment_after_the_crash);
  RUN_TEST(test_cross_pauses_and_resumes);
  RUN_TEST(test_render_shows_a_blinking_bang_while_a_prompt_waits);
  return UNITY_END();
}
