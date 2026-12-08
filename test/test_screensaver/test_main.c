// SCREENSAVER (core/screensaver.c): math helpers, scene cycling / next / hold, fades, the label, the "!",
// determinism, a golden per scene, and a cost check (a frame must be cheap: the device has 25 ms).
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <unity.h>

#include "../golden.h"
#include "core/screensaver.h"

static saver_t s;
static fb_t fb, fb2;

void setUp(void) {
  memset(&s, 0, sizeof(s));
  saver_reset(&s, 42, 1000);
  fb_clear(&fb);
}
void tearDown(void) {}

static void test_sine_table_is_symmetric_and_bounded(void) {
  TEST_ASSERT_EQUAL_INT(0, saver_sin(0));
  TEST_ASSERT_EQUAL_INT(127, saver_sin(64));
  TEST_ASSERT_EQUAL_INT(0, saver_sin(128));
  TEST_ASSERT_EQUAL_INT(-127, saver_sin(192));
  for (uint32_t a = 0; a < 512; a++) {
    TEST_ASSERT_EQUAL_INT(-saver_sin(a), saver_sin(a + 128));
    TEST_ASSERT_TRUE(saver_sin(a) >= -127 && saver_sin(a) <= 127);
  }
}

static void test_isqrt_is_the_floor_square_root(void) {
  for (uint32_t v = 0; v < 70000; v++) {
    uint32_t r = saver_isqrt(v);
    TEST_ASSERT_TRUE(r * r <= v && (r + 1) * (r + 1) > v);
  }
  TEST_ASSERT_EQUAL_UINT32(65535, saver_isqrt(0xFFFFFFFFu));
}

static void test_hue_wheel_hits_the_primaries(void) {
  rgb_t c = saver_hue(0, 255);
  TEST_ASSERT_TRUE(c.r == 255 && c.g == 0 && c.b == 0);
  c = saver_hue(86, 255);
  TEST_ASSERT_TRUE(c.g == 255 && c.r < 10);
  c = saver_hue(172, 255);
  TEST_ASSERT_TRUE(c.b == 255 && c.g < 10);
  c = saver_hue(40, 0);
  TEST_ASSERT_TRUE(c.r == 0 && c.g == 0 && c.b == 0);
}

static void test_scenes_cycle_on_their_own_and_hold_stops_it(void) {
  uint8_t first = s.scene;
  TEST_ASSERT_FALSE(saver_tick(&s, 1000 + SAVER_SCENE_MS - 1));
  TEST_ASSERT_TRUE(saver_tick(&s, 1000 + SAVER_SCENE_MS));
  TEST_ASSERT_EQUAL_UINT8((first + 1) % SAVER_COUNT, s.scene);
  uint32_t now = 1000 + SAVER_SCENE_MS;
  saver_toggle_hold(&s, now);
  TEST_ASSERT_TRUE(s.hold);
  TEST_ASSERT_FALSE(saver_tick(&s, now + 10 * SAVER_SCENE_MS));  // held: stays
  saver_toggle_hold(&s, now + 10 * SAVER_SCENE_MS);
  TEST_ASSERT_FALSE(saver_tick(&s, now + 10 * SAVER_SCENE_MS + 1));  // a full scene again before the next
  TEST_ASSERT_TRUE(saver_tick(&s, now + 11 * SAVER_SCENE_MS));
}

static void test_next_and_previous_wrap_and_show_the_name(void) {
  s.scene = 0;
  saver_next(&s, -1, 5000);
  TEST_ASSERT_EQUAL_UINT8(SAVER_COUNT - 1, s.scene);
  saver_next(&s, +1, 5000);
  TEST_ASSERT_EQUAL_UINT8(0, s.scene);
  TEST_ASSERT_EQUAL_UINT32(5000, s.scene_from);
  TEST_ASSERT_EQUAL_UINT32(5000 + SAVER_LABEL_MS, s.label_until);
  TEST_ASSERT_EQUAL_STRING("AURORA", saver_scene_name(0));
  TEST_ASSERT_EQUAL_STRING("?", saver_scene_name(99));
}

static void test_fades_through_black_between_scenes(void) {
  saver_render(&s, &fb, 1000, false);  // the very first frame of a scene: black
  for (size_t i = 0; i < FB_BYTES; i++) TEST_ASSERT_EQUAL_UINT8(0, fb.px[i]);
  saver_render(&s, &fb, 1000 + SAVER_SCENE_MS, false);  // the end of a cycling scene: black too
  for (size_t i = 0; i < FB_BYTES; i++) TEST_ASSERT_EQUAL_UINT8(0, fb.px[i]);
  saver_render(&s, &fb, 1000 + SAVER_SCENE_MS / 2, false);  // the middle: lit
  int lit = 0;
  for (size_t i = 0; i < FB_BYTES; i++) lit += fb.px[i] > 20;
  TEST_ASSERT_TRUE(lit > 100);
}

static void test_same_inputs_same_frame(void) {
  saver_render(&s, &fb, 12345, false);
  saver_render(&s, &fb2, 12345, false);
  TEST_ASSERT_EQUAL_MEMORY(fb.px, fb2.px, FB_BYTES);
}

static void test_every_scene_is_lit_and_moves(void) {
  for (int sc = 0; sc < SAVER_COUNT; sc++) {
    s.scene = (uint8_t)sc;
    s.scene_from = 0;
    saver_render(&s, &fb, 10000, false);
    saver_render(&s, &fb2, 10400, false);
    int lit = 0, moved = 0;
    for (size_t i = 0; i < FB_BYTES; i++) {
      lit += fb.px[i] > 30;
      moved += fb.px[i] != fb2.px[i];
    }
    TEST_ASSERT_TRUE_MESSAGE(lit > 40, saver_scene_name(sc));
    TEST_ASSERT_TRUE_MESSAGE(moved > 10, saver_scene_name(sc));
  }
}

static void test_goldens_per_scene_label_and_bang(void) {
  static const char* const G[SAVER_COUNT] = {"saver_aurora", "saver_plasma", "saver_lava", "saver_warp",
                                             "saver_rain", "saver_moire", "saver_fireflies"};
  for (int sc = 0; sc < SAVER_COUNT; sc++) {
    s.scene = (uint8_t)sc;
    s.scene_from = 0;
    s.label_until = 0;
    saver_render(&s, &fb, 9000, false);
    golden_check(&fb, G[sc]);
  }
  s.scene = SAVER_LAVA;
  s.scene_from = 0;
  s.hold = true;
  s.label_until = 10000;
  saver_render(&s, &fb, 9000, true);  // name + (HOLD) after △, and the "!" for a waiting prompt
  golden_check(&fb, "saver_label_hold_bang");
}

static void test_a_frame_is_cheap(void) {
  // Host time for every scene over many frames; the device is ~10-20x slower per op, and has 25 ms a frame.
  clock_t c0 = clock();
  int frames = 0;
  for (int sc = 0; sc < SAVER_COUNT; sc++) {
    s.scene = (uint8_t)sc;
    s.scene_from = 0;
    for (int i = 0; i < 60; i++, frames++) saver_render(&s, &fb, 5000 + (uint32_t)i * 25, false);
  }
  double ms = (double)(clock() - c0) * 1000.0 / CLOCKS_PER_SEC / frames;
  char msg[64];
  snprintf(msg, sizeof(msg), "%.3f ms per frame on the host", ms);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE_MESSAGE(ms < 1.0, msg);
}

static void test_state_is_tiny(void) { TEST_ASSERT_TRUE(sizeof(saver_t) <= 32); }

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_sine_table_is_symmetric_and_bounded);
  RUN_TEST(test_isqrt_is_the_floor_square_root);
  RUN_TEST(test_hue_wheel_hits_the_primaries);
  RUN_TEST(test_scenes_cycle_on_their_own_and_hold_stops_it);
  RUN_TEST(test_next_and_previous_wrap_and_show_the_name);
  RUN_TEST(test_fades_through_black_between_scenes);
  RUN_TEST(test_same_inputs_same_frame);
  RUN_TEST(test_every_scene_is_lit_and_moves);
  RUN_TEST(test_goldens_per_scene_label_and_bang);
  RUN_TEST(test_a_frame_is_cheap);
  RUN_TEST(test_state_is_tiny);
  return UNITY_END();
}
