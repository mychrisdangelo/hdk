// DUSTRUN (core/dustrun.c): the racing game on its own — determinism, throttle / brake / steering, the curves'
// outward push, the sand, traffic and scenery hits, checkpoints, laps, finish, time up, pause (OPTIONS), the
// restart guard, the "!" indicator, Switch labels, render goldens. How the app opens / pauses / ticks it: test_app.
#include <string.h>
#include <unity.h>

#include "../golden.h"
#include "core/dustrun.h"

static dustrun_t g;
static fb_t fb;
static uint32_t t;  // the clock the tests drive
static const dustrun_labels_t PS = {.kind = PAD_KIND_DUALSENSE, .layout = FACE_CONFIRM_BOTTOM};
static const dustrun_labels_t SWITCH = {.kind = PAD_KIND_SWITCH_PRO, .layout = FACE_CONFIRM_RIGHT};

#define V DUSTRUN_VMAX
#define SEG DUSTRUN_SEG

void setUp(void) {
  memset(&g, 0, sizeof(g));
  dustrun_reset(&g, 1234);
  fb_clear(&fb);
  t = 1000;
}
void tearDown(void) {}

// One 25 ms step with these held roles / stick; returns its events.
static int step_held(uint32_t held, int stick) {
  dustrun_set_held(&g, held, stick, 0, 0, t);
  int ev = dustrun_tick(&g, t);
  t += DUSTRUN_TICK_MS;
  return ev;
}

// ✕ on the title, then the lights: returns with the race on (first step done at green).
static void go_racing(void) {
  TEST_ASSERT_TRUE(dustrun_press(&g, BTN_CROSS, t));
  TEST_ASSERT_EQUAL(DUSTRUN_COUNTDOWN, g.state);
  while (g.state == DUSTRUN_COUNTDOWN) step_held(0, 0);
  TEST_ASSERT_EQUAL(DUSTRUN_RACING, g.state);
}

// Puts the player at segment `seg` + `off` world units, x, speed; clears the traffic out of the way.
static void place(int seg, int off, int x, int32_t speed) {
  g.pos = (int32_t)seg * SEG + off;
  g.x = x;
  g.speed = speed;
  for (int i = 0; i < DUSTRUN_CARS; i++) {
    g.cars[i].pos = (g.pos + dustrun_track_len() / 3 + i * 300) % dustrun_track_len();
    g.cars[i].passed = 0;
  }
  g.overtakes = 0;
}

// First segment whose curve is `c`.
static int seg_with_curve(int c) {
  for (int s = 0; s < dustrun_track_segs(); s++)
    if (dustrun_curve_at(s) == c) return s;
  TEST_FAIL_MESSAGE("no such curve");
  return -1;
}

static void test_track_is_a_closed_loop_in_flash(void) {
  TEST_ASSERT_EQUAL_INT(dustrun_track_len() / SEG, dustrun_track_segs());
  TEST_ASSERT_EQUAL_INT32(0, dustrun_height_at(0));
  TEST_ASSERT_EQUAL_INT32(0, dustrun_height_at(dustrun_track_len()));  // the hills add up to nothing
  int32_t lo = 0, hi = 0;
  for (int32_t p = 0; p < dustrun_track_len(); p += 64) {
    int32_t h = dustrun_height_at(p);
    lo = h < lo ? h : lo;
    hi = h > hi ? h : hi;
  }
  TEST_ASSERT_TRUE(hi >= 800);   // real hills…
  TEST_ASSERT_TRUE(lo <= -800);  // …and dips
  int cp = dustrun_checkpoint_seg();
  TEST_ASSERT_TRUE(cp > dustrun_track_segs() / 3 && cp < dustrun_track_segs() * 2 / 3);  // about mid-lap
  TEST_ASSERT_TRUE(sizeof(dustrun_t) < 1024);  // the whole game state, in the app's PSRAM struct
}

static void test_new_race_waits_on_the_title(void) {
  TEST_ASSERT_EQUAL(DUSTRUN_TITLE, g.state);
  TEST_ASSERT_EQUAL_INT(1, g.lap);
  TEST_ASSERT_EQUAL_INT32(DUSTRUN_START_S * 40, g.time_left);
  int32_t pos = g.pos;
  TEST_ASSERT_EQUAL_INT(0, dustrun_tick(&g, 100000));
  TEST_ASSERT_EQUAL_INT32(pos, g.pos);
  TEST_ASSERT_FALSE(dustrun_press(&g, BTN_LEFT, 0));
  TEST_ASSERT_FALSE(dustrun_press(&g, BTN_OPTIONS, 0) && g.state != DUSTRUN_TITLE);  // nothing to pause
  TEST_ASSERT_EQUAL(DUSTRUN_TITLE, g.state);
}

static void test_three_lights_then_green(void) {
  TEST_ASSERT_TRUE(dustrun_press(&g, BTN_CROSS, t));
  int lights = 0, steps = 0, ev = 0;
  int32_t pos = g.pos;
  while (g.state == DUSTRUN_COUNTDOWN) {
    ev = step_held(BTN_CROSS, 0);  // revving on the line does nothing yet
    lights += (ev & DUSTRUN_EV_LIGHT) != 0;
    steps++;
  }
  TEST_ASSERT_EQUAL_INT(3, lights);
  TEST_ASSERT_TRUE(ev & DUSTRUN_EV_GO);
  TEST_ASSERT_EQUAL_INT(3 * DUSTRUN_LIGHT_TICKS, steps);
  TEST_ASSERT_EQUAL_INT32(pos, g.pos);
  TEST_ASSERT_EQUAL_INT32(0, g.speed);
}

static void test_same_seed_and_inputs_race_the_same(void) {
  dustrun_t runs[2];
  for (int r = 0; r < 2; r++) {
    dustrun_t* p = &runs[r];
    memset(p, 0, sizeof(*p));
    dustrun_reset(p, 777);
    uint32_t tt = 1000;
    dustrun_press(p, BTN_CROSS, tt);
    for (int k = 0; k < 900; k++) {
      tt += 17;  // frame times that don't line up with the 25 ms step
      if (k == 300) dustrun_press(p, BTN_RIGHT, tt);
      if (k == 500) dustrun_press(p, BTN_SQUARE, tt);
      dustrun_set_held(p, k > 100 && k < 700 ? BTN_CROSS : 0, k > 400 && k < 450 ? -300 : 0, 0, 0, tt);
      dustrun_tick(p, tt);
    }
  }
  TEST_ASSERT_EQUAL_MEMORY(&runs[0], &runs[1], sizeof(dustrun_t));
  TEST_ASSERT_TRUE(runs[0].pos > 1000 || runs[0].pos < 0);  // it really drove
  dustrun_t other;
  memset(&other, 0, sizeof(other));
  dustrun_reset(&other, 778);
  TEST_ASSERT_TRUE(memcmp(other.cars, runs[0].cars, sizeof(other.cars)) != 0);  // another seed, other traffic
}

static void test_throttle_accelerates_to_the_top_and_coasting_slows_slowly(void) {
  go_racing();
  place(0, 0, 0, 0);
  int ticks = 0;
  int32_t last = -1;
  while (g.speed < V && ticks < 400) {
    step_held(BTN_CROSS, 0);
    TEST_ASSERT_TRUE(g.speed > last);
    last = g.speed;
    ticks++;
  }
  TEST_ASSERT_EQUAL_INT32(V, g.speed);
  TEST_ASSERT_TRUE(ticks > 60 && ticks < 160);  // 1.5 .. 4 s to the top
  TEST_ASSERT_EQUAL_INT(240, dustrun_speed_kmh(g.speed));
  for (int i = 0; i < 40; i++) step_held(0, 0);  // a second off the throttle
  TEST_ASSERT_EQUAL_INT32(V - 40 * DUSTRUN_COAST, g.speed);
}

static void test_r2_and_the_analog_trigger_also_accelerate(void) {
  go_racing();
  place(0, 0, 0, 0);
  step_held(BTN_R2, 0);
  TEST_ASSERT_TRUE(g.speed > 0);
  place(0, 0, 0, 0);
  for (int i = 0; i < 400; i++) {  // half a pull holds about half speed
    dustrun_set_held(&g, 0, 0, PAD_TRIGGER_MAX / 2, 0, t);
    dustrun_tick(&g, t);
    t += 25;
  }
  TEST_ASSERT_INT_WITHIN(V / 50, V / 2, g.speed);
}

static void test_brake_stops_fast(void) {
  go_racing();
  place(0, 0, 0, V);
  int ticks = 0;
  while (g.speed > 0 && ticks < 200) {
    step_held(BTN_SQUARE | BTN_CROSS, 0);  // the brake wins over the throttle
    ticks++;
  }
  TEST_ASSERT_TRUE(ticks <= 52);  // ≈ 1.25 s
  g.speed = V;
  step_held(BTN_L2, 0);
  TEST_ASSERT_EQUAL_INT32(V - DUSTRUN_BRAKE, g.speed);
}

static void test_a_press_without_release_info_pulses_the_throttle(void) {
  go_racing();
  place(0, 0, 0, 0);
  dustrun_press(&g, BTN_CROSS, t);  // keyboard / API: no hold information
  for (int i = 0; i < DUSTRUN_PULSE_MS / 25; i++) step_held(0, 0);
  int32_t top = g.speed;
  TEST_ASSERT_TRUE(top > 0);
  step_held(0, 0);
  TEST_ASSERT_EQUAL_INT32(top - DUSTRUN_COAST, g.speed);  // the pulse is over: coasting
  // a real controller: the release ends the pulse at once
  dustrun_press(&g, BTN_CROSS, t);
  step_held(BTN_CROSS, 0);
  int32_t s = g.speed;
  step_held(0, 0);
  TEST_ASSERT_EQUAL_INT32(s - DUSTRUN_COAST, g.speed);
}

static void test_steering_moves_across_the_road_and_needs_speed(void) {
  go_racing();
  place(0, 0, 0, 0);
  step_held(BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL_INT32(0, g.x);  // standing still: no steering
  place(2, 0, 0, V);
  for (int i = 0; i < 10; i++) step_held(BTN_CROSS | BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL_INT32(10 * DUSTRUN_STEER, g.x);  // a straight: full lock right
  int32_t full = g.x;
  place(2, 0, 0, V);
  for (int i = 0; i < 10; i++) step_held(BTN_CROSS, PAD_AXIS_MAX * 5 / 12);  // half the stick
  TEST_ASSERT_TRUE(g.x > full / 3 && g.x < full * 2 / 3);
  place(2, 0, 0, V);
  for (int i = 0; i < 10; i++) step_held(BTN_CROSS, -40);  // inside the dead zone
  TEST_ASSERT_EQUAL_INT32(0, g.x);
  place(2, 0, 0, V);
  dustrun_press(&g, BTN_LEFT, t);  // keyboard: a short steer
  for (int i = 0; i < 20; i++) step_held(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(g.x < 0 && g.x >= -(DUSTRUN_STEER_PULSE_MS / 25 + 1) * DUSTRUN_STEER);
}

static void test_curves_push_the_car_outward_more_with_speed(void) {
  go_racing();
  int right = seg_with_curve(8), left = seg_with_curve(-7);
  place(right + 2, 0, 0, V);
  step_held(BTN_CROSS, 0);
  int32_t fast = g.x;
  TEST_ASSERT_TRUE(fast < 0);  // a right-hander throws you left
  place(right + 2, 0, 0, V / 2);
  step_held(BTN_CROSS, 0);
  int32_t slow = g.x;
  TEST_ASSERT_TRUE(slow < 0 && slow > fast / 3);  // ∝ speed²
  place(left + 2, 0, 0, V);
  step_held(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(g.x > 0);
  // the big right-hander can't be held flat out at full lock: you drift wide unless you lift
  place(right + 1, 0, 0, V);
  for (int i = 0; i < 30; i++) {
    g.speed = V;
    step_held(BTN_CROSS | BTN_RIGHT, 0);
  }
  TEST_ASSERT_TRUE(g.x < 0);
  place(right + 1, 0, 0, V * 3 / 4);  // at 3/4 speed you can
  for (int i = 0; i < 30; i++) {
    g.speed = V * 3 / 4;
    step_held(BTN_RIGHT, 0);
  }
  TEST_ASSERT_TRUE(g.x > 0);
}

static void test_the_sand_slows_you_and_rumbles(void) {
  go_racing();
  place(1, 0, DUSTRUN_EDGE + 40, V);
  int sand_ev = 0;
  for (int i = 0; i < 80; i++) sand_ev += (step_held(BTN_CROSS, 0) & DUSTRUN_EV_SAND) != 0;
  TEST_ASSERT_EQUAL_INT32(DUSTRUN_SAND_MAX, g.speed);
  TEST_ASSERT_EQUAL_INT(80 / DUSTRUN_SAND_EV_TICKS, sand_ev);
  place(1, 0, DUSTRUN_EDGE - 10, V);  // still on the kerb: flat out
  TEST_ASSERT_FALSE(step_held(BTN_CROSS, 0) & DUSTRUN_EV_SAND);
  TEST_ASSERT_EQUAL_INT32(V, g.speed);
  place(1, 0, DUSTRUN_X_MAX, V);
  for (int i = 0; i < 20; i++) step_held(BTN_CROSS | BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL_INT32(DUSTRUN_X_MAX, g.x);  // the desert ends somewhere
}

static void test_rear_ending_a_car_bumps_you_back(void) {
  go_racing();
  place(3, 0, 0, V);
  dustrun_car_t* c = &g.cars[0];
  c->pos = g.pos + 100;
  c->x = 40;
  c->speed = V / 2;
  int ev = step_held(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(ev & DUSTRUN_EV_CRASH);
  TEST_ASSERT_TRUE(g.speed < c->speed);
  TEST_ASSERT_EQUAL_INT32(c->pos - DUSTRUN_CAR_LEN, g.pos);
  TEST_ASSERT_TRUE(g.bump_ticks > 0);
  // a car one lane over: you just pass it
  place(3, 0, 0, V);
  c->pos = g.pos + 100;
  c->x = DUSTRUN_ONE * 2 / 3;
  c->passed = 0;
  int crashes = 0;
  for (int i = 0; i < 20; i++) crashes += (step_held(BTN_CROSS, 0) & DUSTRUN_EV_CRASH) != 0;
  TEST_ASSERT_EQUAL_INT(0, crashes);
  TEST_ASSERT_EQUAL_INT(1, g.overtakes);
}

static void test_hitting_a_cactus_or_post_nearly_stops_you(void) {
  go_racing();
  int s = 1;  // the first post after the start (posts every other segment)
  while (s < 40) {
    place(s, SEG - 10, 0, V);
    g.x = (s % 4 == 0) ? DUSTRUN_ONE * 3 / 2 : -DUSTRUN_ONE * 3 / 2;
    if (s % 4 == 0 || s % 4 == 2) break;
    s++;
  }
  place(s - 1, SEG - 10, g.x, V);
  int ev = step_held(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(ev & DUSTRUN_EV_SCENERY);
  TEST_ASSERT_TRUE(g.speed < V / 4);
  place(s - 1, SEG - 10, 0, V);  // on the road: nothing to hit
  TEST_ASSERT_FALSE(step_held(BTN_CROSS, 0) & DUSTRUN_EV_SCENERY);
}

static void test_checkpoint_adds_time_once_per_lap(void) {
  go_racing();
  int cp = dustrun_checkpoint_seg();
  place(cp - 1, SEG - 20, 0, V);
  int32_t left = g.time_left;
  int ev = step_held(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(ev & DUSTRUN_EV_CHECKPOINT);
  TEST_ASSERT_EQUAL_INT32(left - 1 + DUSTRUN_CP_S * 40, g.time_left);
  TEST_ASSERT_TRUE(g.cp_done);
  TEST_ASSERT_EQUAL(DUSTRUN_BAN_CHECK, g.banner);
  place(cp - 1, SEG - 20, 0, V);  // (can't drive back, but even so) no second bonus
  TEST_ASSERT_FALSE(step_held(BTN_CROSS, 0) & DUSTRUN_EV_CHECKPOINT);
}

static void test_lap_line_counts_after_the_checkpoint_and_times_the_lap(void) {
  go_racing();
  // the start: crossing the line right after green is not a lap
  for (int i = 0; i < 200 && g.pos > SEG; i++) step_held(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_INT(1, g.lap);
  g.cp_done = true;
  g.race_ticks = 1200;
  place(dustrun_track_segs() - 1, SEG - 20, 0, V);
  int32_t left = g.time_left;
  int ev = step_held(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(ev & DUSTRUN_EV_LAP);
  TEST_ASSERT_EQUAL_INT(2, g.lap);
  TEST_ASSERT_EQUAL_UINT32(1201, g.last_lap);
  TEST_ASSERT_EQUAL_UINT32(1201, g.best_lap);
  TEST_ASSERT_EQUAL_UINT32(1201, g.lap_start);
  TEST_ASSERT_EQUAL_INT32(left - 1 + DUSTRUN_LAP_S * 40, g.time_left);
  TEST_ASSERT_FALSE(g.cp_done);
  TEST_ASSERT_EQUAL(DUSTRUN_BAN_LAP, g.banner);
  g.cp_done = true;  // a quicker second lap
  g.race_ticks = 1201 + 1100;
  place(dustrun_track_segs() - 1, SEG - 20, 0, V);
  step_held(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_INT(3, g.lap);
  TEST_ASSERT_EQUAL_UINT32(1101, g.best_lap);
  TEST_ASSERT_EQUAL(DUSTRUN_BAN_FINAL, g.banner);
}

static void finish_now(void) {
  g.lap = DUSTRUN_LAPS;
  g.cp_done = true;
  place(dustrun_track_segs() - 1, SEG - 20, 0, V);
  int ev = step_held(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(ev & DUSTRUN_EV_FINISH);
  TEST_ASSERT_EQUAL(DUSTRUN_FINISHED, g.state);
}

static void test_third_lap_finishes_and_the_best_race_is_kept(void) {
  go_racing();
  g.race_ticks = 3600;
  finish_now();
  TEST_ASSERT_TRUE(g.new_best);
  TEST_ASSERT_EQUAL_UINT32(3601, g.best_race);
  int32_t pos = g.pos;
  TEST_ASSERT_EQUAL_INT(0, dustrun_tick(&g, t + 5000));  // nothing moves after the flag
  TEST_ASSERT_EQUAL_INT32(pos, g.pos);
  // restart guard, then a new race keeps the session's bests
  uint32_t end = g.ended_at;
  TEST_ASSERT_TRUE(dustrun_press(&g, BTN_CROSS, end + DUSTRUN_GUARD_MS - 1));
  TEST_ASSERT_EQUAL(DUSTRUN_FINISHED, g.state);
  t = end + DUSTRUN_GUARD_MS;
  dustrun_press(&g, BTN_CROSS, t);
  TEST_ASSERT_EQUAL(DUSTRUN_COUNTDOWN, g.state);  // straight to the lights
  TEST_ASSERT_EQUAL_UINT32(3601, g.best_race);
  TEST_ASSERT_EQUAL_INT(1, g.lap);
  while (g.state == DUSTRUN_COUNTDOWN) step_held(0, 0);
  g.race_ticks = 4000;  // a slower race: not the best
  finish_now();
  TEST_ASSERT_FALSE(g.new_best);
  TEST_ASSERT_EQUAL_UINT32(3601, g.best_race);
}

static void test_clock_running_out_is_game_over(void) {
  go_racing();
  place(3, 0, 0, 0);
  g.time_left = 3;
  int ev = 0;
  for (int i = 0; i < 3; i++) ev |= step_held(0, 0);
  TEST_ASSERT_TRUE(ev & DUSTRUN_EV_TIMEUP);
  TEST_ASSERT_EQUAL(DUSTRUN_TIMEUP, g.state);
  TEST_ASSERT_EQUAL_INT32(0, g.time_left);
  TEST_ASSERT_FALSE(dustrun_press(&g, BTN_RIGHT, t));
  uint32_t end = g.ended_at;
  dustrun_press(&g, BTN_CROSS, end + 100);  // mashing: swallowed
  TEST_ASSERT_EQUAL(DUSTRUN_TIMEUP, g.state);
  dustrun_press(&g, BTN_CROSS, end + DUSTRUN_GUARD_MS);
  TEST_ASSERT_EQUAL(DUSTRUN_COUNTDOWN, g.state);
  TEST_ASSERT_EQUAL_INT32(DUSTRUN_START_S * 40, g.time_left);
}

static void test_options_pauses_and_resumes_without_catching_up(void) {
  go_racing();
  place(3, 0, 0, V / 2);
  step_held(BTN_CROSS, 0);
  TEST_ASSERT_TRUE(dustrun_press(&g, BTN_OPTIONS, t));
  TEST_ASSERT_EQUAL(DUSTRUN_PAUSED, g.state);
  int32_t pos = g.pos, left = g.time_left;
  uint32_t steps = g.steps;
  TEST_ASSERT_EQUAL_INT(0, dustrun_tick(&g, t + 10000));
  TEST_ASSERT_EQUAL_INT32(pos, g.pos);
  TEST_ASSERT_FALSE(dustrun_press(&g, BTN_RIGHT, t + 10000));
  t += 20000;
  dustrun_press(&g, BTN_OPTIONS, t);
  TEST_ASSERT_EQUAL(DUSTRUN_RACING, g.state);
  dustrun_tick(&g, t);
  TEST_ASSERT_EQUAL_UINT32(steps + 1, g.steps);  // one step, not 800 catching up
  TEST_ASSERT_EQUAL_INT32(left - 1, g.time_left);
  // ✕ resumes too; pausing from outside (the app) during the lights freezes them
  dustrun_pause(&g);
  TEST_ASSERT_EQUAL(DUSTRUN_PAUSED, g.state);
  dustrun_press(&g, BTN_CROSS, t);
  TEST_ASSERT_EQUAL(DUSTRUN_RACING, g.state);
  setUp();
  dustrun_press(&g, BTN_CROSS, t);
  step_held(0, 0);
  int cd = g.countdown;
  dustrun_pause(&g);
  dustrun_tick(&g, t + 60000);
  TEST_ASSERT_EQUAL_INT(cd, g.countdown);
  dustrun_press(&g, BTN_OPTIONS, t + 60000);
  TEST_ASSERT_EQUAL(DUSTRUN_COUNTDOWN, g.state);
  dustrun_pause(&g);  // and nothing to pause on the title / result screens
  setUp();
  dustrun_pause(&g);
  TEST_ASSERT_EQUAL(DUSTRUN_TITLE, g.state);
}

// A driver who keeps to the middle and lifts for the sharpest bends finishes; one who dawdles doesn't.
static int bot_race(int throttle_pct, uint32_t* lap1) {
  go_racing();
  for (int i = 0; i < 40 * 200 && g.state == DUSTRUN_RACING; i++) {
    int c = dustrun_curve_at((int)(g.pos / SEG) + 2);
    int target = 0;  // the middle, or around the next car in the way
    for (int k = 0; k < DUSTRUN_CARS; k++) {
      int32_t dz = (g.cars[k].pos - g.pos + dustrun_track_len()) % dustrun_track_len();
      if (dz < 6 * SEG && g.cars[k].x - target < 150 && g.cars[k].x - target > -150)
        target = g.cars[k].x > 0 ? g.cars[k].x - 160 : g.cars[k].x + 160;
    }
    int stick = (int)((target - g.x) * 6) - c * 40;  // aim, and lean into the bend
    stick = stick > 511 ? 511 : stick < -512 ? -512 : stick;
    bool lift = (c >= 7 || c <= -7) && g.speed > V * 4 / 5;
    dustrun_set_held(&g, lift ? BTN_SQUARE : 0, stick, lift ? 0 : PAD_TRIGGER_MAX * throttle_pct / 100, 0, t);
    dustrun_tick(&g, t);
    t += 25;
    if (g.lap == 2 && !*lap1) *lap1 = g.last_lap;
  }
  return g.state;
}

static void test_a_clean_driver_finishes_and_a_slow_one_runs_out_of_time(void) {
  uint32_t lap1 = 0;
  TEST_ASSERT_EQUAL(DUSTRUN_FINISHED, bot_race(100, &lap1));
  TEST_ASSERT_TRUE(lap1 > 28 * 40 && lap1 < 38 * 40);  // ≈ half a minute a lap
  TEST_ASSERT_TRUE(g.time_left < 30 * 40);  // and not by a mile
  TEST_ASSERT_TRUE(g.overtakes > 0);
  setUp();
  lap1 = 0;
  TEST_ASSERT_EQUAL(DUSTRUN_TIMEUP, bot_race(55, &lap1));
}

static bool pink_bang(void) {
  rgb_t c = fb_get(&fb, 61, 1);
  return c.r == 255 && c.g == 60 && c.b == 200;
}

static void test_bang_blinks_when_a_claude_prompt_waits(void) {
  dustrun_render(&g, &fb, 300, true, PS);  // (300/300) % 2 == 1: on
  TEST_ASSERT_TRUE(pink_bang());
  fb_clear(&fb);
  dustrun_render(&g, &fb, 600, true, PS);  // blink off
  TEST_ASSERT_FALSE(pink_bang());
  fb_clear(&fb);
  dustrun_render(&g, &fb, 300, false, PS);
  TEST_ASSERT_FALSE(pink_bang());
}

// ---------------------------------------------------------------- goldens (look: tools/tb.py png --scale 8)

static void test_golden_title(void) {
  dustrun_render(&g, &fb, 0, false, PS);
  golden_check(&fb, "dustrun_title");
  fb_clear(&fb);
  dustrun_render(&g, &fb, 0, false, SWITCH);
  golden_check(&fb, "dustrun_title_switch");  // A instead of ✕
}

static void test_golden_countdown(void) {
  dustrun_press(&g, BTN_CROSS, t);
  for (int i = 0; i < DUSTRUN_LIGHT_TICKS + 2; i++) step_held(0, 0);
  dustrun_render(&g, &fb, t, false, PS);
  golden_check(&fb, "dustrun_countdown");  // two red lights
}

static void race_to(int seg, int x, int32_t speed) {
  go_racing();
  for (int i = 0; i < 30; i++) step_held(BTN_CROSS, 0);  // past the green lights
  place(seg, 0, x, speed);
  step_held(BTN_CROSS, 0);
}

static void test_golden_straight(void) {
  race_to(2, 0, V);
  g.cars[0].pos = g.pos + 5 * SEG;  // traffic ahead: one near, one far
  g.cars[0].x = -DUSTRUN_ONE * 2 / 3;
  g.cars[1].pos = g.pos + 14 * SEG;
  g.cars[1].x = DUSTRUN_ONE * 2 / 3;
  dustrun_render(&g, &fb, t, true, PS);  // the "!" blinks on (Claude needs you)
  golden_check(&fb, "dustrun_straight");
}

static void test_golden_curve(void) {
  race_to(seg_with_curve(8) + 3, 0, V * 3 / 4);
  g.cars[2].pos = g.pos + 7 * SEG;
  dustrun_render(&g, &fb, t, false, PS);
  golden_check(&fb, "dustrun_curve");
}

static void test_golden_hill(void) {
  race_to(50, 0, V);  // climbing to the first crest
  dustrun_render(&g, &fb, t, false, PS);
  golden_check(&fb, "dustrun_hill");
  setUp();
  race_to(61, 0, V);  // just over it: the road falls away
  dustrun_render(&g, &fb, t, false, PS);
  golden_check(&fb, "dustrun_crest");
}

static void test_golden_crash(void) {
  race_to(3, 0, V);
  dustrun_car_t* c = &g.cars[0];
  c->pos = g.pos + 120;
  c->x = 30;
  c->speed = V / 2;
  TEST_ASSERT_TRUE(step_held(BTN_CROSS, 0) & DUSTRUN_EV_CRASH);
  step_held(BTN_CROSS, 0);
  dustrun_render(&g, &fb, t, false, PS);
  golden_check(&fb, "dustrun_crash");
}

static void test_golden_checkpoint(void) {
  race_to(dustrun_checkpoint_seg() - 4, DUSTRUN_ONE / 3, V);
  for (int i = 0; i < 20; i++) step_held(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(DUSTRUN_BAN_CHECK, g.banner);
  dustrun_render(&g, &fb, t, false, PS);
  golden_check(&fb, "dustrun_checkpoint");
}

static void test_golden_finish(void) {
  go_racing();
  g.race_ticks = 3725;
  g.best_lap = 1180;
  finish_now();
  dustrun_render(&g, &fb, g.ended_at + 100, false, PS);
  golden_check(&fb, "dustrun_finish_guard");  // the result, no button yet
  fb_clear(&fb);
  dustrun_render(&g, &fb, g.ended_at + DUSTRUN_GUARD_MS, false, PS);
  golden_check(&fb, "dustrun_finish");
}

static void test_golden_timeup(void) {
  race_to(140, -DUSTRUN_ONE / 2, V / 3);
  g.lap = 2;
  g.time_left = 1;
  step_held(0, 0);
  TEST_ASSERT_EQUAL(DUSTRUN_TIMEUP, g.state);
  dustrun_render(&g, &fb, g.ended_at + DUSTRUN_GUARD_MS, false, PS);
  golden_check(&fb, "dustrun_timeup");
}

static void test_golden_paused(void) {
  race_to(60, 0, V / 2);
  dustrun_press(&g, BTN_OPTIONS, t);
  dustrun_render(&g, &fb, t, false, PS);
  golden_check(&fb, "dustrun_paused");
  fb_clear(&fb);
  dustrun_render(&g, &fb, t, false, SWITCH);
  golden_check(&fb, "dustrun_paused_switch");  // PLUS = GO
}

int main(int argc, char** argv) {
  (void)argc;
  (void)argv;
  UNITY_BEGIN();
  RUN_TEST(test_track_is_a_closed_loop_in_flash);
  RUN_TEST(test_new_race_waits_on_the_title);
  RUN_TEST(test_three_lights_then_green);
  RUN_TEST(test_same_seed_and_inputs_race_the_same);
  RUN_TEST(test_throttle_accelerates_to_the_top_and_coasting_slows_slowly);
  RUN_TEST(test_r2_and_the_analog_trigger_also_accelerate);
  RUN_TEST(test_brake_stops_fast);
  RUN_TEST(test_a_press_without_release_info_pulses_the_throttle);
  RUN_TEST(test_steering_moves_across_the_road_and_needs_speed);
  RUN_TEST(test_curves_push_the_car_outward_more_with_speed);
  RUN_TEST(test_the_sand_slows_you_and_rumbles);
  RUN_TEST(test_rear_ending_a_car_bumps_you_back);
  RUN_TEST(test_hitting_a_cactus_or_post_nearly_stops_you);
  RUN_TEST(test_checkpoint_adds_time_once_per_lap);
  RUN_TEST(test_lap_line_counts_after_the_checkpoint_and_times_the_lap);
  RUN_TEST(test_third_lap_finishes_and_the_best_race_is_kept);
  RUN_TEST(test_clock_running_out_is_game_over);
  RUN_TEST(test_options_pauses_and_resumes_without_catching_up);
  RUN_TEST(test_a_clean_driver_finishes_and_a_slow_one_runs_out_of_time);
  RUN_TEST(test_bang_blinks_when_a_claude_prompt_waits);
  RUN_TEST(test_golden_title);
  RUN_TEST(test_golden_countdown);
  RUN_TEST(test_golden_straight);
  RUN_TEST(test_golden_curve);
  RUN_TEST(test_golden_hill);
  RUN_TEST(test_golden_crash);
  RUN_TEST(test_golden_checkpoint);
  RUN_TEST(test_golden_finish);
  RUN_TEST(test_golden_timeup);
  RUN_TEST(test_golden_paused);
  return UNITY_END();
}
