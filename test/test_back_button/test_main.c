// The Tidbyt's back button: restart counting (EN wiring), the GPIO press / hold detector, and the screens and
// effects it drives (core/back_button.c, core/reset_screen.c).
#include "../harness.h"
#include "core/back_button.h"

// ---------------------------------------------------------------- restarts

static void test_quick_restarts_forget_at_3_and_ask_at_5(void) {
  rb_boot_t s = {0};
  TEST_ASSERT_EQUAL(RB_NONE, rb_on_boot(&s, true, false));  // a normal power-on
  TEST_ASSERT_EQUAL(RB_NONE, rb_on_boot(&s, true, false));
  TEST_ASSERT_EQUAL(RB_FORGET_CONTROLLERS, rb_on_boot(&s, true, false));
  TEST_ASSERT_EQUAL(RB_NONE, rb_on_boot(&s, true, false));
  TEST_ASSERT_EQUAL(RB_CONFIRM_ALL, rb_on_boot(&s, true, false));
  TEST_ASSERT_FALSE(s.armed);  // not yet: a restart right away (a tool) is just another restart
  TEST_ASSERT_EQUAL_UINT8(0, s.count);
  s.armed = true;  // the shell arms it after the question has shown RB_ARM_AFTER_MS
  TEST_ASSERT_EQUAL(RB_RESET_ALL, rb_on_boot(&s, true, false));  // one more while asked = yes
  TEST_ASSERT_FALSE(s.armed);
  TEST_ASSERT_EQUAL(RB_NONE, rb_on_boot(&s, true, false));  // and it starts over
  TEST_ASSERT_EQUAL_UINT8(1, s.count);
}

static void test_settled_count_starts_over(void) {
  rb_boot_t s = {0};
  rb_on_boot(&s, true, false);
  rb_on_boot(&s, true, false);
  s.count = 0;  // the shell clears it after RB_SETTLE_MS up
  TEST_ASSERT_EQUAL(RB_NONE, rb_on_boot(&s, true, false));
  TEST_ASSERT_EQUAL(RB_NONE, rb_on_boot(&s, true, false));
  TEST_ASSERT_EQUAL(RB_FORGET_CONTROLLERS, rb_on_boot(&s, true, false));
}

static void test_a_reset_loop_never_wipes(void) {
  // esptool-style: the chip restarts again and again, faster than RB_ARM_AFTER_MS, so the shell never arms
  rb_boot_t s = {0};
  for (int i = 0; i < 40; i++) TEST_ASSERT_NOT_EQUAL(RB_RESET_ALL, rb_on_boot(&s, true, false));
}

static void test_crashes_never_count_and_drop_the_question(void) {
  rb_boot_t s = {.count = 2};
  TEST_ASSERT_EQUAL(RB_NONE, rb_on_boot(&s, false, false));  // panic / watchdog / brownout / esp_restart
  TEST_ASSERT_EQUAL_UINT8(0, s.count);
  s.armed = true;
  TEST_ASSERT_EQUAL(RB_NONE, rb_on_boot(&s, false, false));  // a crash while asked is never a yes
  TEST_ASSERT_FALSE(s.armed);
}

static void test_a_gpio_button_turns_restart_counting_off(void) {
  rb_boot_t s = {.count = 2, .armed = true};
  for (int i = 0; i < 6; i++) TEST_ASSERT_EQUAL(RB_NONE, rb_on_boot(&s, true, true));
  TEST_ASSERT_EQUAL_UINT8(0, s.count);
  TEST_ASSERT_FALSE(s.armed);
}

// ---------------------------------------------------------------- GPIO detector

static rb_gpio_t g;
static uint32_t t;

static rb_action_t hold_for(bool down, uint32_t ms, bool confirming) {  // 10 ms samples
  rb_action_t got = RB_NONE;
  for (uint32_t e = 0; e < ms; e += 10) {
    t += 10;
    rb_action_t a = rb_gpio_sample(&g, down, t, confirming);
    if (a != RB_NONE) got = a;
  }
  return got;
}

static void gpio_ready(void) {
  t = 0;
  rb_gpio_init(&g, t);
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(false, 600, false));  // seen released: armed
}

static void test_gpio_stuck_pressed_from_power_on_never_acts(void) {
  t = 0;
  rb_gpio_init(&g, t);
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(true, 60000, false));  // wrong pin / stuck low: nothing, ever
  TEST_ASSERT_EQUAL_UINT32(0, rb_gpio_held_ms(&g, t));
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(false, 100, false));  // released only briefly: still not armed
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(true, 200, false));
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(false, 100, false));
  TEST_ASSERT_EQUAL_UINT32(0, g.presses);
}

static void test_gpio_press_hold_and_bounce(void) {
  gpio_ready();
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(true, 20, false));  // a 20 ms blip is bounce
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(false, 100, false));
  TEST_ASSERT_EQUAL_UINT32(0, g.presses);
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(true, 200, false));
  TEST_ASSERT_EQUAL(RB_PAIR, hold_for(false, 100, false));
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(true, 3500, false));
  TEST_ASSERT_TRUE(rb_gpio_held_ms(&g, t) >= 3400);
  TEST_ASSERT_EQUAL(RB_FORGET_CONTROLLERS, hold_for(false, 100, false));
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(true, 11000, false));
  TEST_ASSERT_EQUAL(RB_CONFIRM_ALL, hold_for(false, 100, false));
  TEST_ASSERT_EQUAL(RB_NONE, hold_for(true, 150, true));
  TEST_ASSERT_EQUAL(RB_RESET_ALL, hold_for(false, 100, true));  // asked: a press is yes
  TEST_ASSERT_EQUAL_UINT32(4, g.presses);
}

// ---------------------------------------------------------------- the app: screens and effects

static void feed(bool down, uint32_t ms) {  // the shell's loop: one sample + tick every 25 ms
  for (uint32_t e = 0; e < ms; e += 25) {
    now += 25;
    app_back_button_sample(&app, down, now, &fx);
    app_on_tick(&app, now, &fx);
  }
}

static void golden_now(const char* name) {
  fb_t fb;
  app_render(&app, &fb, now);
  golden_check(&fb, name);
}

static void button_ready(void) { feed(false, 600); }

static void test_short_press_opens_pairing(void) {
  button_ready();
  feed(true, 200);
  TEST_ASSERT_EQUAL(RST_SCREEN_NONE, app.rst.screen);  // a quick press never flashes the hold screen
  feed(false, 100);
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  TEST_ASSERT_NOT_NULL(last_fx(FX_BT_PAIR));
  TEST_ASSERT_EQUAL(0, count_fx(FX_BT_FORGET));
}

static void test_hold_shows_what_letting_go_does_then_forgets_controllers(void) {
  button_ready();
  feed(true, 1000);
  TEST_ASSERT_EQUAL(RST_SCREEN_HOLD, app.rst.screen);
  golden_now("reset_hold_pair");
  feed(true, 3000);
  golden_now("reset_hold_forget");
  feed(false, 100);
  TEST_ASSERT_EQUAL(1, count_fx(FX_BT_FORGET));
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  TEST_ASSERT_EQUAL(RST_SCREEN_FORGOT, app.rst.screen);
  golden_now("reset_controllers_forgotten");
  feed(false, 3000);  // then the pairing screen itself
  TEST_ASSERT_EQUAL(RST_SCREEN_NONE, app.rst.screen);
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
}

static void test_long_hold_asks_and_back_button_again_confirms(void) {
  button_ready();
  feed(true, 10500);
  golden_now("reset_hold_everything");
  feed(false, 100);
  TEST_ASSERT_TRUE(app_reset_confirming(&app, now));
  TEST_ASSERT_EQUAL(0, count_fx(FX_RESET_ALL));
  golden_now("reset_confirm");
  feed(true, 100);
  feed(false, 100);
  TEST_ASSERT_EQUAL(1, count_fx(FX_RESET_ALL));
  TEST_ASSERT_EQUAL(RST_SCREEN_RESETTING, app.rst.screen);
  golden_now("reset_resetting");
  press(BTN_PS, 0);  // nothing gets past it while the device restarts
  TEST_ASSERT_EQUAL(RST_SCREEN_RESETTING, app.rst.screen);
}

static void test_confirm_with_the_controller_or_say_no(void) {
  app_back_button(&app, RB_CONFIRM_ALL, now, &fx);
  press(BTN_CIRCLE, 0);  // no
  TEST_ASSERT_FALSE(app_reset_confirming(&app, now));
  TEST_ASSERT_EQUAL(0, count_fx(FX_RESET_ALL));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);  // the ○ was used up by the question
  app_back_button(&app, RB_CONFIRM_ALL, now, &fx);
  press(BTN_TRIANGLE, 0);  // any other button is a no too
  TEST_ASSERT_EQUAL(0, count_fx(FX_RESET_ALL));
  app_back_button(&app, RB_CONFIRM_ALL, now, &fx);
  press(BTN_CROSS, 0);  // the controller's yes
  TEST_ASSERT_EQUAL(1, count_fx(FX_RESET_ALL));
}

static void test_unanswered_question_is_a_no(void) {
  app_back_button(&app, RB_CONFIRM_ALL, now, &fx);
  feed(false, RB_CONFIRM_MS + 100);
  TEST_ASSERT_FALSE(app_reset_confirming(&app, now));
  TEST_ASSERT_EQUAL(RST_SCREEN_NONE, app.rst.screen);
  TEST_ASSERT_EQUAL(0, count_fx(FX_RESET_ALL));
}

static void test_question_names_the_switch_buttons(void) {
  app.pad.kind = PAD_KIND_SWITCH_PRO;
  app.pad.connected = true;
  app_back_button(&app, RB_CONFIRM_ALL, now, &fx);
  golden_now("reset_confirm_switch");
}

static void test_restart_path_forget_and_done_screens(void) {
  app_back_button(&app, RB_FORGET_CONTROLLERS, now, &fx);  // the 3rd quick restart
  TEST_ASSERT_EQUAL(1, count_fx(FX_BT_FORGET));
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  press(BTN_CROSS, 0);  // got it: dismisses, nothing else happens
  TEST_ASSERT_EQUAL(RST_SCREEN_NONE, app.rst.screen);
  TEST_ASSERT_EQUAL(VIEW_PAIR, app.view);
  app_reset_done(&app, now);  // after the wipe
  golden_now("reset_done");
  feed(false, 6100);
  TEST_ASSERT_EQUAL(RST_SCREEN_NONE, app.rst.screen);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_quick_restarts_forget_at_3_and_ask_at_5);
  RUN_TEST(test_settled_count_starts_over);
  RUN_TEST(test_a_reset_loop_never_wipes);
  RUN_TEST(test_crashes_never_count_and_drop_the_question);
  RUN_TEST(test_a_gpio_button_turns_restart_counting_off);
  RUN_TEST(test_gpio_stuck_pressed_from_power_on_never_acts);
  RUN_TEST(test_gpio_press_hold_and_bounce);
  RUN_TEST(test_short_press_opens_pairing);
  RUN_TEST(test_hold_shows_what_letting_go_does_then_forgets_controllers);
  RUN_TEST(test_long_hold_asks_and_back_button_again_confirms);
  RUN_TEST(test_confirm_with_the_controller_or_say_no);
  RUN_TEST(test_unanswered_question_is_a_no);
  RUN_TEST(test_question_names_the_switch_buttons);
  RUN_TEST(test_restart_path_forget_and_done_screens);
  return UNITY_END();
}
