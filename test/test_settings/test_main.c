// SETTINGS: the rules (core/settings.c), the SETTINGS app (rows, ←/→, colour balance page), the idle rules
// (screensaver by itself, screen off, what wakes it, prompts always win), rumble off, /api/v1/settings, READ's
// ↑/↓ being the same TEXT SPEED, and goldens.
#include "../harness.h"
#include "core/api_json.h"
#include "core/app_internal.h"
#include "core/settings.h"

#define MIN_MS 60000u

// ---------------------------------------------------------------- rules

static void test_defaults_keep_todays_look(void) {
  settings_t s;
  settings_defaults(&s);
  TEST_ASSERT_EQUAL_UINT8(SET_BRIGHT_DEFAULT, s.brightness);
  TEST_ASSERT_EQUAL_INT(7, settings_panel_brightness(s.brightness));  // the OE time the firmware always used
  for (int c = 0; c < 3; c++) TEST_ASSERT_EQUAL_UINT8(100, s.gain[c]);
  TEST_ASSERT_EQUAL_UINT32(0, settings_saver_ms(&s));  // nothing happens by itself unless you ask
  TEST_ASSERT_EQUAL_UINT32(0, settings_off_ms(&s));
  TEST_ASSERT_EQUAL_UINT8(1, s.text_speed);
  TEST_ASSERT_TRUE(s.rumble);
  TEST_ASSERT_FALSE(settings_sanitize(&s));
}

static void test_brightness_steps_rise_and_never_reach_off(void) {
  int last = 0;
  for (int i = 0; i < SET_BRIGHT_STEPS; i++) {
    int v = settings_panel_brightness((uint8_t)i);
    TEST_ASSERT_TRUE(v > last);
    TEST_ASSERT_TRUE(v >= 1 && v <= 64);
    last = v;
  }
  TEST_ASSERT_EQUAL_INT(settings_panel_brightness(SET_BRIGHT_STEPS - 1), settings_panel_brightness(200));  // clamped
}

static void test_steps_clamp_at_the_ends(void) {
  settings_t s;
  settings_defaults(&s);
  s.brightness = 0;
  TEST_ASSERT_FALSE(settings_step_brightness(&s, -1));
  s.brightness = SET_BRIGHT_STEPS - 1;
  TEST_ASSERT_FALSE(settings_step_brightness(&s, +1));
  TEST_ASSERT_FALSE(settings_step_gain(&s, 0, +1));  // 100 is the top
  for (int i = 0; i < 20; i++) settings_step_gain(&s, 2, -1);
  TEST_ASSERT_EQUAL_UINT8(SET_GAIN_MIN, s.gain[2]);  // half, never off
  TEST_ASSERT_FALSE(settings_step_gain(&s, 3, -1));  // no fourth colour
  TEST_ASSERT_TRUE(settings_step_saver(&s, +1));
  TEST_ASSERT_EQUAL_UINT32(5 * MIN_MS, settings_saver_ms(&s));
  for (int i = 0; i < 10; i++) settings_step_off(&s, +1);
  TEST_ASSERT_EQUAL_UINT32(120 * MIN_MS, settings_off_ms(&s));
}

static void test_sanitize_fixes_anything_out_of_range(void) {
  settings_t s = {.brightness = 99, .gain = {0, 255, 73}, .saver_after = 9, .off_after = 9, .text_speed = 7, .rumble = true};
  TEST_ASSERT_TRUE(settings_sanitize(&s));
  TEST_ASSERT_EQUAL_UINT8(SET_BRIGHT_STEPS - 1, s.brightness);
  TEST_ASSERT_EQUAL_UINT8(50, s.gain[0]);
  TEST_ASSERT_EQUAL_UINT8(100, s.gain[1]);
  TEST_ASSERT_EQUAL_UINT8(70, s.gain[2]);  // down to a 5 % step
  TEST_ASSERT_EQUAL_UINT8(0, s.saver_after);
  TEST_ASSERT_EQUAL_UINT8(0, s.off_after);
  TEST_ASSERT_EQUAL_UINT8(1, s.text_speed);
}

static void test_pack_round_trips_and_rejects_other_versions(void) {
  settings_t s, t;
  settings_defaults(&s);
  s.brightness = 6;
  s.gain[1] = 85;
  s.saver_after = 2;
  s.off_after = 3;
  s.text_speed = 2;
  s.rumble = false;
  uint8_t b[SET_PACKED_LEN];
  settings_pack(&s, b);
  TEST_ASSERT_TRUE(settings_unpack(&t, b, sizeof(b)));
  TEST_ASSERT_EQUAL_MEMORY(&s, &t, sizeof(s));
  b[0] = 99;  // a future layout: defaults, never garbage
  TEST_ASSERT_FALSE(settings_unpack(&t, b, sizeof(b)));
  TEST_ASSERT_EQUAL_UINT8(SET_BRIGHT_DEFAULT, t.brightness);
  TEST_ASSERT_FALSE(settings_unpack(&t, b, 3));
  TEST_ASSERT_FALSE(settings_unpack(&t, NULL, 0));
  settings_pack(&s, b);
  b[1] = 200;  // an old blob with a bad value: unpacked and fixed
  TEST_ASSERT_TRUE(settings_unpack(&t, b, sizeof(b)));
  TEST_ASSERT_EQUAL_UINT8(SET_BRIGHT_STEPS - 1, t.brightness);
}

static void test_names_and_minutes_lookups(void) {
  TEST_ASSERT_EQUAL_INT(2, settings_speed_from_name("Fast"));
  TEST_ASSERT_EQUAL_INT(0, settings_speed_from_name("slow"));
  TEST_ASSERT_EQUAL_INT(-1, settings_speed_from_name("fastest"));
  TEST_ASSERT_EQUAL_INT(-1, settings_speed_from_name(NULL));
  TEST_ASSERT_EQUAL_INT(3, settings_saver_index(30));
  TEST_ASSERT_EQUAL_INT(-1, settings_saver_index(7));
  TEST_ASSERT_EQUAL_INT(2, settings_off_index(60));
  TEST_ASSERT_EQUAL_INT(-1, settings_off_index(45));
  char d[128];
  settings_t s;
  settings_defaults(&s);
  settings_describe(&s, d, sizeof(d));
  TEST_ASSERT_EQUAL_STRING("bright 4/8 gains 100/100/100 saver never off never speed NORMAL rumble on", d);
}

// ---------------------------------------------------------------- the app

static void test_settings_app_changes_brightness_and_saves_it(void) {
  open_app(MENU_APP_SETTINGS);
  TEST_ASSERT_EQUAL(VIEW_SETTINGS, app.view);
  render_golden("settings_list");
  fx_free(&fx);
  press(BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL_UINT8(SET_BRIGHT_DEFAULT + 1, app.set.brightness);
  fx_t* f = last_fx(FX_SETTINGS);
  TEST_ASSERT_NOT_NULL(f);  // applied + saved by the shell
  TEST_ASSERT_EQUAL_UINT8(SET_BRIGHT_DEFAULT + 1, f->settings.brightness);
  for (int i = 0; i < 10; i++) press(BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL_UINT8(SET_BRIGHT_STEPS - 1, app.set.brightness);
  render_golden("settings_list_bright_max");
  fx_free(&fx);
  press(BTN_CROSS, 0);  // ✕ on BRIGHT stops at the top (no wrap to the dimmest)
  TEST_ASSERT_EQUAL_UINT8(SET_BRIGHT_STEPS - 1, app.set.brightness);
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_SETTINGS));
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
}

static void test_rows_change_order_saver_off_speed_rumble(void) {
  open_app(MENU_APP_SETTINGS);
  press(BTN_DOWN, 0);  // COLOURS
  press(BTN_DOWN, 0);  // ORDER
  fx_free(&fx);
  press(BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL_UINT8(1, app.display_order);
  TEST_ASSERT_NOT_NULL(last_fx(FX_DISPLAY));
  press(BTN_LEFT, 0);
  TEST_ASSERT_EQUAL_UINT8(0, app.display_order);
  press(BTN_DOWN, 0);  // SAVER
  press(BTN_RIGHT, 0);
  press(BTN_RIGHT, 0);
  TEST_ASSERT_EQUAL_UINT32(15 * MIN_MS, settings_saver_ms(&app.set));
  render_golden("settings_list_saver");
  press(BTN_DOWN, 0);  // SCREEN OFF
  for (int i = 0; i < 4; i++) press(BTN_CROSS, 0);  // ✕ steps forward and wraps: 30 60 120 → NEVER
  TEST_ASSERT_EQUAL_UINT32(0, settings_off_ms(&app.set));
  press(BTN_DOWN, 0);  // SPEED
  press(BTN_LEFT, 0);
  TEST_ASSERT_EQUAL_UINT8(0, app.set.text_speed);
  press(BTN_DOWN, 0);  // RUMBLE
  fx_free(&fx);
  press(BTN_CROSS, 0);
  TEST_ASSERT_FALSE(app.set.rumble);
  TEST_ASSERT_FALSE(last_fx(FX_SETTINGS)->settings.rumble);
  render_golden("settings_list_rumble_off");
  press(BTN_DOWN, 0);  // DEFAULTS
  press(BTN_DOWN, 0);  // wraps to BRIGHT
  TEST_ASSERT_EQUAL_UINT8(0, app.setui.cursor);
}

static void test_colour_balance_page(void) {
  open_app(MENU_APP_SETTINGS);
  press(BTN_DOWN, 0);
  press(BTN_CROSS, 0);  // COLOURS → the balance page
  TEST_ASSERT_EQUAL_UINT8(1, app.setui.page);
  render_golden("settings_colours");
  press(BTN_DOWN, 0);  // GREEN
  fx_free(&fx);
  press(BTN_LEFT, 0);
  press(BTN_LEFT, 0);
  TEST_ASSERT_EQUAL_UINT8(90, app.set.gain[1]);
  TEST_ASSERT_EQUAL_UINT8(90, last_fx(FX_SETTINGS)->settings.gain[1]);
  TEST_ASSERT_EQUAL_INT(1, count_fx(FX_SETTINGS));  // one per call: the newest values
  press(BTN_DOWN, 0);  // BLUE
  press(BTN_LEFT, 0);
  render_golden("settings_colours_adjusted");
  press(BTN_TRIANGLE, 0);  // all back to 100 %
  TEST_ASSERT_EQUAL_UINT8(100, app.set.gain[1]);
  TEST_ASSERT_EQUAL_UINT8(100, app.set.gain[2]);
  press(BTN_CIRCLE, 0);  // back to the list, not the menu
  TEST_ASSERT_EQUAL(VIEW_SETTINGS, app.view);
  TEST_ASSERT_EQUAL_UINT8(0, app.setui.page);
}

static void test_rumble_off_keeps_the_light_only(void) {
  TEST_ASSERT_EQUAL_UINT16(120, app_rumble_ms(&app, 120));
  app.set.rumble = false;
  TEST_ASSERT_EQUAL_UINT16(0, app_rumble_ms(&app, 120));
}

static void test_read_speed_is_the_saved_text_speed(void) {
  hook("/hooks", "SessionStart", "s1", "mac-a", NULL);
  press(BTN_TRIANGLE, 0);  // READ on the session's screen
  TEST_ASSERT_TRUE(app.read_mode);
  fx_free(&fx);
  press(BTN_UP, 0);
  TEST_ASSERT_EQUAL_UINT8(2, app.set.text_speed);
  TEST_ASSERT_NOT_NULL(last_fx(FX_SETTINGS));  // saved like the SETTINGS row
  fx_free(&fx);
  press(BTN_UP, 0);  // already the fastest: nothing to save
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_SETTINGS));
}

// ---------------------------------------------------------------- idle

static void tick_to(uint32_t t) {
  while ((int32_t)(t - now) > 0) {
    now += 1000;
    app_on_tick(&app, now, &fx);
  }
}

static void test_nothing_happens_by_itself_by_default(void) {
  tick_to(now + 180 * MIN_MS);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_FALSE(app_screen_dark(&app));
  TEST_ASSERT_EQUAL_STRING("on", app_screen_state(&app));
}

static void test_screensaver_starts_by_itself_and_a_press_only_returns(void) {
  app.set.saver_after = (uint8_t)settings_saver_index(5);
  tick_to(now + 5 * MIN_MS - 2000);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  tick_to(now + 3000);
  TEST_ASSERT_EQUAL(VIEW_SAVER, app.view);
  TEST_ASSERT_EQUAL_STRING("saver", app_screen_state(&app));
  press(BTN_CROSS, 0);  // wakes only: back home, nothing chosen
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_FALSE(app.saver_auto);
  tick_to(now + 4 * MIN_MS);  // the idle clock started again at the press
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

static void test_screensaver_by_itself_from_the_menu_returns_to_the_menu(void) {
  app.set.saver_after = (uint8_t)settings_saver_index(5);
  press(BTN_PS, 0);
  tick_to(now + 6 * MIN_MS);
  TEST_ASSERT_EQUAL(VIEW_SAVER, app.view);
  press(BTN_LEFT, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
}

static void test_screensaver_never_interrupts_a_game_or_setup(void) {
  app.set.saver_after = (uint8_t)settings_saver_index(5);
  open_app(MENU_APP_SNAKE);
  tick_to(now + 30 * MIN_MS);
  TEST_ASSERT_EQUAL(VIEW_SNAKE, app.view);
}

static void test_a_prompt_takes_the_screen_from_the_screensaver(void) {
  app.set.saver_after = (uint8_t)settings_saver_index(5);
  tick_to(now + 6 * MIN_MS);
  TEST_ASSERT_EQUAL(VIEW_SAVER, app.view);
  post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_FALSE(app.saver_auto);
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
}

static void test_claude_activity_ends_the_screensaver(void) {
  hook("/hooks", "SessionStart", "s1", "mac-a", NULL);
  app.set.saver_after = (uint8_t)settings_saver_index(5);
  tick_to(now + 6 * MIN_MS);
  TEST_ASSERT_EQUAL(VIEW_SAVER, app.view);
  now += 10;
  hook("/hooks", "UserPromptSubmit", "s1", "mac-a", "\"prompt\":\"go\"");
  app_on_tick(&app, now, &fx);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);  // you see Claude working again
}

static void test_screen_off_blanks_and_wakes(void) {
  app.set.off_after = (uint8_t)settings_off_index(30);
  tick_to(now + 31 * MIN_MS);
  TEST_ASSERT_TRUE(app_screen_dark(&app));
  TEST_ASSERT_EQUAL_STRING("dark", app_screen_state(&app));
  fb_t fb;
  app_render(&app, &fb, now);
  for (size_t i = 0; i < FB_BYTES; i++) TEST_ASSERT_EQUAL_UINT8(0, fb.px[i]);
  press(BTN_PS, 0);  // wakes only: the menu does not open
  TEST_ASSERT_FALSE(app_screen_dark(&app));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

static void test_screen_off_after_the_screensaver_one_press_brings_it_all_back(void) {
  app.set.saver_after = (uint8_t)settings_saver_index(5);
  app.set.off_after = (uint8_t)settings_off_index(30);
  tick_to(now + 31 * MIN_MS);
  TEST_ASSERT_TRUE(app_screen_dark(&app));
  TEST_ASSERT_EQUAL(VIEW_SAVER, app.view);
  press(BTN_CROSS, 0);
  TEST_ASSERT_FALSE(app_screen_dark(&app));
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
}

static void test_a_prompt_always_shows_on_a_dark_screen(void) {
  app.set.off_after = (uint8_t)settings_off_index(30);
  tick_to(now + 31 * MIN_MS);
  TEST_ASSERT_TRUE(app_screen_dark(&app));
  post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_FALSE(app_screen_dark(&app));  // drawn at once, before any tick
  fb_t fb;
  app_render(&app, &fb, now);
  int lit = 0;
  for (size_t i = 0; i < FB_BYTES; i++) lit += fb.px[i] > 0;
  TEST_ASSERT_TRUE(lit > 50);
  app_on_tick(&app, now + 1000, &fx);
  TEST_ASSERT_FALSE(app.dark);
}

static void test_screen_never_goes_dark_on_a_prompt(void) {
  app.set.off_after = (uint8_t)settings_off_index(30);
  app.decide_timeout_ms = 90 * MIN_MS;  // a prompt left waiting longer than SCREEN OFF AFTER
  post("/hooks/decide", "permission_request_bash", "mac-a");
  tick_to(now + 60 * MIN_MS);
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  TEST_ASSERT_FALSE(app_screen_dark(&app));
}

// ---------------------------------------------------------------- /api/v1/settings

// DEFAULTS: ✕ arms ("SURE?"), ✕ again within 4 s restores everything but the colour order; anything else (or
// waiting) disarms, so a stray press can't wipe your settings.
static void test_restore_defaults_needs_two_presses_and_keeps_the_colour_order(void) {
  app.set.brightness = 6;
  app.set.gain[1] = 80;
  app.set.rumble = false;
  app.display_order = 1;
  open_app(MENU_APP_SETTINGS);
  press(BTN_UP, 0);  // wraps to DEFAULTS, the last row
  fx_free(&fx);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL_UINT8(6, app.set.brightness);  // armed only
  TEST_ASSERT_EQUAL_INT(0, count_fx(FX_SETTINGS));
  app.now_ms = now;
  render_golden("settings_defaults_sure");
  press(BTN_DOWN, 0);  // another button: disarmed
  press(BTN_UP, 0);
  press(BTN_CROSS, 0);  // arms again
  now += 7000;          // too late (6 s window)
  press(BTN_CROSS, 0);  // this press disarms (timed out) and arms afresh
  TEST_ASSERT_EQUAL_UINT8(6, app.set.brightness);
  now += 1000;
  press(BTN_CROSS, 0);  // confirmed
  settings_t d;
  settings_defaults(&d);
  TEST_ASSERT_EQUAL_UINT8(d.brightness, app.set.brightness);
  TEST_ASSERT_EQUAL_UINT8(d.gain[1], app.set.gain[1]);
  TEST_ASSERT_TRUE(app.set.rumble == d.rumble);
  TEST_ASSERT_EQUAL_UINT8(1, app.display_order);  // the panel's wiring is kept
  TEST_ASSERT_NOT_NULL(last_fx(FX_SETTINGS));     // saved
  TEST_ASSERT_EQUAL_UINT32(0, app.setui.reset_armed);
}

static void test_api_restores_defaults(void) {
  app.set.brightness = 6;
  app.set.saver_after = 2;
  app.display_order = 2;
  fx_free(&fx);
  uint32_t id = request("POST", "/api/v1/settings", "{\"defaults\":true}", NULL);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  settings_t d;
  settings_defaults(&d);
  TEST_ASSERT_EQUAL_UINT8(d.brightness, app.set.brightness);
  TEST_ASSERT_EQUAL_UINT8(d.saver_after, app.set.saver_after);
  TEST_ASSERT_EQUAL_UINT8(2, app.display_order);
  TEST_ASSERT_NOT_NULL(last_fx(FX_SETTINGS));
  id = request("POST", "/api/v1/settings", "{\"defaults\":true,\"brightness\":5}", NULL);  // defaults, then this
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_EQUAL_UINT8(5, app.set.brightness);
}

static void test_api_reads_and_changes_settings(void) {
  uint32_t id = request("GET", "/api/v1/settings", NULL, NULL);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"brightness\":3"));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"text_speed\":\"normal\""));
  fx_free(&fx);
  id = request("POST", "/api/v1/settings",
               "{\"brightness\":6,\"red\":90,\"saver_after\":15,\"off_after\":60,\"text_speed\":\"fast\",\"rumble\":false,"
               "\"colour_order\":\"brg\"}",
               NULL);
  TEST_ASSERT_EQUAL_INT(200, status_of(id));
  TEST_ASSERT_EQUAL_UINT8(6, app.set.brightness);
  TEST_ASSERT_EQUAL_UINT8(90, app.set.gain[0]);
  TEST_ASSERT_EQUAL_UINT32(15 * MIN_MS, settings_saver_ms(&app.set));
  TEST_ASSERT_EQUAL_UINT32(60 * MIN_MS, settings_off_ms(&app.set));
  TEST_ASSERT_EQUAL_UINT8(2, app.set.text_speed);
  TEST_ASSERT_FALSE(app.set.rumble);
  TEST_ASSERT_EQUAL_STRING("brg", DISPLAY_ORDERS[app.display_order]);
  TEST_ASSERT_NOT_NULL(last_fx(FX_SETTINGS));
  TEST_ASSERT_NOT_NULL(last_fx(FX_DISPLAY));
  TEST_ASSERT_NOT_NULL(strstr(body_of(id), "\"colour_order\":\"brg\""));
}

static void test_api_refuses_bad_values_and_changes_nothing(void) {
  static const char* const BAD[] = {
      "{\"brightness\":8}",   "{\"brightness\":2.5}",      "{\"red\":40}",         "{\"green\":93}",
      "{\"saver_after\":7}",  "{\"off_after\":45}",        "{\"text_speed\":\"warp\"}", "{\"rumble\":1}",
      "{\"colour_order\":\"rrr\"}", "[1,2]",               "{\"brightness\":5,\"blue\":10}",
  };
  for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
    fx_free(&fx);
    uint32_t id = request("POST", "/api/v1/settings", BAD[i], NULL);
    TEST_ASSERT_EQUAL_INT_MESSAGE(400, status_of(id), BAD[i]);
    TEST_ASSERT_NULL_MESSAGE(last_fx(FX_SETTINGS), BAD[i]);
  }
  TEST_ASSERT_EQUAL_UINT8(SET_BRIGHT_DEFAULT, app.set.brightness);  // the valid half of the last one didn't apply
}

static void test_api_needs_the_token_and_never_the_setup_network(void) {
  snprintf(app.token, sizeof(app.token), "%s", "secret-token");
  TEST_ASSERT_EQUAL_INT(401, status_of(request("POST", "/api/v1/settings", "{\"brightness\":7}", NULL)));
  TEST_ASSERT_EQUAL_INT(401, status_of(request("POST", "/api/v1/settings", "{\"brightness\":7}", "wrong")));
  TEST_ASSERT_EQUAL_INT(200, status_of(request("POST", "/api/v1/settings", "{\"brightness\":7}", "secret-token")));
  TEST_ASSERT_NOT_EQUAL(200, status_of(send("POST", "/api/v1/settings", "{\"brightness\":0}", NULL, "secret-token", false, true)));
  TEST_ASSERT_EQUAL_UINT8(7, app.set.brightness);
  TEST_ASSERT_EQUAL_INT(200, status_of(request_trusted("GET", "/api/v1/settings", NULL)));  // the USB cable
}

static void test_page_preview_shows_the_test_pattern_for_a_while(void) {
  request("POST", "/api/v1/settings", "{\"green\":80,\"preview\":true}", NULL);
  render_golden_at("settings_preview", now);
  fb_t fb;
  app_render(&app, &fb, now + 9000);  // over: the home screen again
  TEST_ASSERT_FALSE(fb.px[0] == 255 && fb.px[1] == 255 && fb.px[2] == 255);
}

static void test_state_reports_the_screen(void) {
  app.set.off_after = (uint8_t)settings_off_index(30);
  tick_to(now + 31 * MIN_MS);
  char* s = api_state_json(&app);
  TEST_ASSERT_NOT_NULL(strstr(s, "\"screen\":\"dark\""));
  free(s);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_defaults_keep_todays_look);
  RUN_TEST(test_brightness_steps_rise_and_never_reach_off);
  RUN_TEST(test_steps_clamp_at_the_ends);
  RUN_TEST(test_sanitize_fixes_anything_out_of_range);
  RUN_TEST(test_pack_round_trips_and_rejects_other_versions);
  RUN_TEST(test_names_and_minutes_lookups);
  RUN_TEST(test_settings_app_changes_brightness_and_saves_it);
  RUN_TEST(test_rows_change_order_saver_off_speed_rumble);
  RUN_TEST(test_colour_balance_page);
  RUN_TEST(test_rumble_off_keeps_the_light_only);
  RUN_TEST(test_read_speed_is_the_saved_text_speed);
  RUN_TEST(test_nothing_happens_by_itself_by_default);
  RUN_TEST(test_screensaver_starts_by_itself_and_a_press_only_returns);
  RUN_TEST(test_screensaver_by_itself_from_the_menu_returns_to_the_menu);
  RUN_TEST(test_screensaver_never_interrupts_a_game_or_setup);
  RUN_TEST(test_a_prompt_takes_the_screen_from_the_screensaver);
  RUN_TEST(test_claude_activity_ends_the_screensaver);
  RUN_TEST(test_screen_off_blanks_and_wakes);
  RUN_TEST(test_screen_off_after_the_screensaver_one_press_brings_it_all_back);
  RUN_TEST(test_a_prompt_always_shows_on_a_dark_screen);
  RUN_TEST(test_screen_never_goes_dark_on_a_prompt);
  RUN_TEST(test_restore_defaults_needs_two_presses_and_keeps_the_colour_order);
  RUN_TEST(test_api_restores_defaults);
  RUN_TEST(test_api_reads_and_changes_settings);
  RUN_TEST(test_api_refuses_bad_values_and_changes_nothing);
  RUN_TEST(test_api_needs_the_token_and_never_the_setup_network);
  RUN_TEST(test_page_preview_shows_the_test_pattern_for_a_while);
  RUN_TEST(test_state_reports_the_screen);
  return UNITY_END();
}
