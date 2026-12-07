// Frame pacing, change detection and ticker timing (core/frame.c, core/ui/text.c).
#include <string.h>
#include <unity.h>

#include "core/app.h"
#include "core/frame.h"
#include "core/ui/text.h"

void setUp(void) {}
void tearDown(void) {}

// ---------------------------------------------------------------- ticker timing

// Rendered at frame-grid times, every ticker pixel step is on screen for exactly the same number of frames
// (the old 33 ms loop showed steps for alternating 1 and 2 frames: judder).
static void test_ticker_steps_evenly_on_the_frame_grid(void) {
  const int tw = 200;  // wide text: one lap is long
  const int per_step = TICKER_STEP_MS / FRAME_MS;
  int prev = text_ticker_offset(tw, TICKER_PAUSE_MS), held = 0, steps = 0;
  TEST_ASSERT_EQUAL_INT(0, prev);
  for (uint32_t t = TICKER_PAUSE_MS + FRAME_MS; t < TICKER_PAUSE_MS + 100 * TICKER_STEP_MS; t += FRAME_MS) {
    int off = text_ticker_offset(tw, t);
    if (off == prev) {
      held++;
      continue;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(prev + 1, off, "ticker moves one pixel at a time");
    TEST_ASSERT_EQUAL_INT_MESSAGE(per_step, held + 1, "every step is shown for the same number of frames");
    prev = off;
    held = 0;
    steps++;
  }
  TEST_ASSERT_EQUAL_INT(99, steps);
}

// Offset is a pure function of time (frame-rate independent), pauses at the start of each lap, and laps.
static void test_ticker_offset_is_time_based_and_laps(void) {
  const int tw = 100;
  const uint32_t lap = TICKER_PAUSE_MS + (uint32_t)(tw + TICKER_GAP) * TICKER_STEP_MS;
  TEST_ASSERT_EQUAL_INT(0, text_ticker_offset(tw, 0));
  TEST_ASSERT_EQUAL_INT(0, text_ticker_offset(tw, TICKER_PAUSE_MS - 1));
  TEST_ASSERT_EQUAL_INT(0, text_ticker_offset(tw, TICKER_PAUSE_MS + TICKER_STEP_MS - 1));
  TEST_ASSERT_EQUAL_INT(1, text_ticker_offset(tw, TICKER_PAUSE_MS + TICKER_STEP_MS));
  TEST_ASSERT_EQUAL_INT(10, text_ticker_offset(tw, TICKER_PAUSE_MS + 10 * TICKER_STEP_MS + 7));
  TEST_ASSERT_EQUAL_INT(tw + TICKER_GAP - 1, text_ticker_offset(tw, lap - 1));
  TEST_ASSERT_EQUAL_INT(0, text_ticker_offset(tw, lap));  // next lap starts with the pause
  TEST_ASSERT_EQUAL_INT(3, text_ticker_offset(tw, 5 * lap + TICKER_PAUSE_MS + 3 * TICKER_STEP_MS));
  TEST_ASSERT_EQUAL_INT(1000 / TICKER_STEP_MS, 20);  // 20 px/s: speed the views were designed for
}

// ---------------------------------------------------------------- pacer

static void test_pacer_renders_at_grid_time_even_when_late(void) {
  frame_pacer_t p;
  frame_pacer_init(&p, 1007);
  uint32_t ft = 0;
  TEST_ASSERT_EQUAL_UINT32(18, frame_pacer_wait_ms(&p, 1007));  // next slot 1025
  TEST_ASSERT_FALSE(frame_pacer_due(&p, 1024, &ft));
  TEST_ASSERT_TRUE(frame_pacer_due(&p, 1031, &ft));  // woke 6 ms late
  TEST_ASSERT_EQUAL_UINT32(1025, ft);                // ...but renders the slot's time
  TEST_ASSERT_EQUAL_UINT32(19, frame_pacer_wait_ms(&p, 1031));
  TEST_ASSERT_FALSE(frame_pacer_due(&p, 1049, &ft));
  TEST_ASSERT_TRUE(frame_pacer_due(&p, 1050, &ft));
  TEST_ASSERT_EQUAL_UINT32(1050, ft);
  TEST_ASSERT_EQUAL_UINT32(0, p.skipped);
}

static void test_pacer_skips_missed_frames_without_bursting(void) {
  frame_pacer_t p;
  frame_pacer_init(&p, 1000);  // next 1025
  uint32_t ft = 0;
  TEST_ASSERT_TRUE(frame_pacer_due(&p, 1100, &ft));  // a 75 ms stall: slots 1025, 1050, 1075 passed
  TEST_ASSERT_EQUAL_UINT32(1100, ft);                // render the newest slot once
  TEST_ASSERT_EQUAL_UINT32(3, p.skipped);            // 1025, 1050, 1075 never shown
  TEST_ASSERT_FALSE(frame_pacer_due(&p, 1101, &ft)); // no catch-up burst
  TEST_ASSERT_TRUE(frame_pacer_due(&p, 1125, &ft));
  TEST_ASSERT_EQUAL_UINT32(1125, ft);
  TEST_ASSERT_EQUAL_UINT32(2, p.frames);
}

// With a jittery loop (wake-ups 0-20 ms late), the ticker still steps exactly every TICKER_STEP_MS / FRAME_MS
// frames because frames render at grid time.
static void test_jittery_loop_still_scrolls_evenly(void) {
  frame_pacer_t p;
  frame_pacer_init(&p, 0);
  uint32_t seed = 12345, ft;
  int prev = -1, held = 0, uneven = 0, steps = 0;
  for (uint32_t slot = FRAME_MS; slot < 20000; slot += FRAME_MS) {
    seed = seed * 1103515245u + 12345u;
    uint32_t woke = slot + (seed >> 16) % 21;  // 0..20 ms late, < one frame
    TEST_ASSERT_TRUE(frame_pacer_due(&p, woke, &ft));
    TEST_ASSERT_EQUAL_UINT32(slot, ft);
    int off = text_ticker_offset(1000, ft);
    if (ft < TICKER_PAUSE_MS + TICKER_STEP_MS) {
      prev = off;
      continue;
    }
    if (off == prev) {
      held++;
      continue;
    }
    if (steps++ && held + 1 != TICKER_STEP_MS / FRAME_MS) uneven++;  // (the first step only ends the pause)
    prev = off;
    held = 0;
  }
  TEST_ASSERT_EQUAL_INT(0, (int)p.skipped);
  TEST_ASSERT_TRUE(steps > 300);
  TEST_ASSERT_EQUAL_INT(0, uneven);
}

// ---------------------------------------------------------------- change detection

static frame_dedupe_t dd;  // 6KB: static, like on the device
static fb_t fb;

static void test_dedupe_pushes_only_changes(void) {
  memset(&dd, 0, sizeof(dd));
  fb_clear(&fb);
  TEST_ASSERT_TRUE(frame_dedupe_changed(&dd, &fb));  // first frame always goes out
  TEST_ASSERT_FALSE(frame_dedupe_changed(&dd, &fb));
  fb_px(&fb, 3, 4, rgb(1, 2, 3));
  TEST_ASSERT_TRUE(frame_dedupe_changed(&dd, &fb));
  TEST_ASSERT_FALSE(frame_dedupe_changed(&dd, &fb));
  frame_dedupe_reset(&dd);  // e.g. the panel was cleared behind our back
  TEST_ASSERT_TRUE(frame_dedupe_changed(&dd, &fb));
  TEST_ASSERT_EQUAL_UINT32(3, dd.pushed);
  TEST_ASSERT_EQUAL_UINT32(2, dd.unchanged);
}

// The real home screen at 40 fps: only frames that differ are pushed (ticker steps + blinks), not all 40/s.
static app_t app;
static void test_home_screen_pushes_only_when_something_moves(void) {
  app_init(&app, 0);
  memset(&dd, 0, sizeof(dd));
  frame_pacer_t p;
  frame_pacer_init(&p, 0);
  uint32_t ft;
  for (uint32_t t = 0; t <= 10000; t++)
    if (frame_pacer_due(&p, t, &ft)) {
      app_render(&app, &fb, ft);
      frame_dedupe_changed(&dd, &fb);
    }
  TEST_ASSERT_EQUAL_UINT32(400, p.frames);
  // Over 10 s: ≤ 20 ticker steps/s + a 600 ms blink. Anything near 400 means we re-push identical frames.
  TEST_ASSERT_TRUE_MESSAGE(dd.pushed <= 10 * 20 + 20, "too many pushes for a mostly static screen");
  TEST_ASSERT_TRUE(dd.unchanged >= 400 - dd.pushed);
  TEST_ASSERT_TRUE(dd.pushed > 0);
}

// A screen with nothing animated is pushed once.
static void test_static_frame_pushed_once(void) {
  memset(&dd, 0, sizeof(dd));
  for (int i = 0; i < 40; i++) {
    fb_clear(&fb);
    text_ticker(&fb, 0, 0, 64, "SHORT", rgb(255, 255, 255), (uint32_t)i * FRAME_MS);  // fits: static
    frame_dedupe_changed(&dd, &fb);
  }
  TEST_ASSERT_EQUAL_UINT32(1, dd.pushed);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_ticker_steps_evenly_on_the_frame_grid);
  RUN_TEST(test_ticker_offset_is_time_based_and_laps);
  RUN_TEST(test_pacer_renders_at_grid_time_even_when_late);
  RUN_TEST(test_pacer_skips_missed_frames_without_bursting);
  RUN_TEST(test_jittery_loop_still_scrolls_evenly);
  RUN_TEST(test_dedupe_pushes_only_changes);
  RUN_TEST(test_home_screen_pushes_only_when_something_moves);
  RUN_TEST(test_static_frame_pushed_once);
  return UNITY_END();
}
