// Controller mapping layer (core/padmap) + the on-screen button helper (core/ui/btn): positions → roles per
// controller kind and face layout, names/letters per controller, player-LED fallback.
#include <unity.h>

#include "../golden.h"
#include "core/padmap.h"
#include "core/ui/btn.h"

void setUp(void) {}
void tearDown(void) {}

static const uint32_t FACE = BTN_CROSS | BTN_CIRCLE | BTN_SQUARE | BTN_TRIANGLE;

static void test_defaults_nintendo_confirms_right(void) {
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_RIGHT, padmap_default_layout(PAD_KIND_SWITCH_PRO));
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_RIGHT, padmap_default_layout(PAD_KIND_JOYCON));
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_BOTTOM, padmap_default_layout(PAD_KIND_DUALSENSE));
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_BOTTOM, padmap_default_layout(PAD_KIND_DUALSHOCK4));
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_BOTTOM, padmap_default_layout(PAD_KIND_OTHER));
}

static void test_bottom_layout_is_identity_for_playstation(void) {
  for (uint32_t bit = 1; bit <= BTN_MUTE; bit <<= 1)
    TEST_ASSERT_EQUAL_HEX32(bit, padmap_to_roles(PAD_KIND_DUALSENSE, FACE_CONFIRM_BOTTOM, bit));
  TEST_ASSERT_EQUAL_HEX32(FACE | BTN_R2, padmap_to_roles(PAD_KIND_DUALSENSE, FACE_CONFIRM_BOTTOM, FACE | BTN_R2));
}

static void test_right_layout_swaps_only_confirm_and_back(void) {
  pad_kind_t k = PAD_KIND_SWITCH_PRO;
  TEST_ASSERT_EQUAL_HEX32(BTN_CROSS, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_CIRCLE));      // A (right) = confirm
  TEST_ASSERT_EQUAL_HEX32(BTN_CIRCLE, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_CROSS));      // B (bottom) = back
  TEST_ASSERT_EQUAL_HEX32(BTN_SQUARE, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_SQUARE));     // Y (left) stays
  TEST_ASSERT_EQUAL_HEX32(BTN_TRIANGLE, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_TRIANGLE)); // X (top) stays
  TEST_ASSERT_EQUAL_HEX32(BTN_CROSS | BTN_CIRCLE, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_CROSS | BTN_CIRCLE));
  TEST_ASSERT_EQUAL_HEX32(BTN_CROSS | BTN_R2, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_CIRCLE | BTN_R2));  // ZR+A
  // a DualSense set to RIGHT = YES (○ confirms) swaps the same way
  TEST_ASSERT_EQUAL_HEX32(BTN_CROSS, padmap_to_roles(PAD_KIND_DUALSENSE, FACE_CONFIRM_RIGHT, BTN_CIRCLE));
  // and a Switch pad set to PLAYSTATION style: B (bottom) confirms
  TEST_ASSERT_EQUAL_HEX32(BTN_CROSS, padmap_to_roles(k, FACE_CONFIRM_BOTTOM, BTN_CROSS));
}

static void test_switch_system_buttons(void) {
  pad_kind_t k = PAD_KIND_SWITCH_PRO;
  TEST_ASSERT_EQUAL_HEX32(BTN_PS, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_PS));            // Home = menu
  TEST_ASSERT_EQUAL_HEX32(BTN_CREATE, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_CREATE));    // −
  TEST_ASSERT_EQUAL_HEX32(BTN_CREATE, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_MUTE));      // Capture
  TEST_ASSERT_EQUAL_HEX32(BTN_OPTIONS, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_OPTIONS));  // +
  TEST_ASSERT_EQUAL_HEX32(BTN_L2 | BTN_R2, padmap_to_roles(k, FACE_CONFIRM_RIGHT, BTN_L2 | BTN_R2));  // ZL/ZR
  // DualSense mute stays mute
  TEST_ASSERT_EQUAL_HEX32(BTN_MUTE, padmap_to_roles(PAD_KIND_DUALSENSE, FACE_CONFIRM_BOTTOM, BTN_MUTE));
  // sideways Joy-Con: Bluepad32 reports Home (right one) / − (left one) as Select → our menu
  TEST_ASSERT_EQUAL_HEX32(BTN_PS, padmap_to_roles(PAD_KIND_JOYCON, FACE_CONFIRM_RIGHT, BTN_CREATE));
  TEST_ASSERT_EQUAL_HEX32(BTN_OPTIONS, padmap_to_roles(PAD_KIND_JOYCON, FACE_CONFIRM_RIGHT, BTN_OPTIONS));
}

static void test_names_per_controller(void) {
  TEST_ASSERT_EQUAL_STRING("CROSS", padmap_button_name(PAD_KIND_DUALSENSE, FACE_CONFIRM_BOTTOM, BTN_CROSS));
  TEST_ASSERT_EQUAL_STRING("CIRCLE", padmap_button_name(PAD_KIND_DUALSENSE, FACE_CONFIRM_RIGHT, BTN_CROSS));
  TEST_ASSERT_EQUAL_STRING("SQUARE", padmap_button_name(PAD_KIND_DUALSENSE, FACE_CONFIRM_BOTTOM, BTN_SQUARE));
  TEST_ASSERT_EQUAL_STRING("PS", padmap_button_name(PAD_KIND_DUALSENSE, FACE_CONFIRM_BOTTOM, BTN_PS));
  TEST_ASSERT_EQUAL_STRING("SHARE", padmap_button_name(PAD_KIND_DUALSHOCK4, FACE_CONFIRM_BOTTOM, BTN_CREATE));
  TEST_ASSERT_EQUAL_STRING("A", padmap_button_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT, BTN_CROSS));
  TEST_ASSERT_EQUAL_STRING("B", padmap_button_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT, BTN_CIRCLE));
  TEST_ASSERT_EQUAL_STRING("B", padmap_button_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_BOTTOM, BTN_CROSS));
  TEST_ASSERT_EQUAL_STRING("A", padmap_button_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_BOTTOM, BTN_CIRCLE));
  TEST_ASSERT_EQUAL_STRING("Y", padmap_button_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT, BTN_SQUARE));
  TEST_ASSERT_EQUAL_STRING("X", padmap_button_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT, BTN_TRIANGLE));
  TEST_ASSERT_EQUAL_STRING("HOME", padmap_button_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT, BTN_PS));
  TEST_ASSERT_EQUAL_STRING("HOME/-", padmap_button_name(PAD_KIND_JOYCON, FACE_CONFIRM_RIGHT, BTN_PS));
  TEST_ASSERT_EQUAL_STRING("MINUS", padmap_button_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT, BTN_CREATE));
  TEST_ASSERT_EQUAL_STRING("PLUS", padmap_button_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT, BTN_OPTIONS));
  TEST_ASSERT_EQUAL_STRING("ZR", padmap_button_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT, BTN_R2));
  TEST_ASSERT_EQUAL_STRING("HOME", padmap_button_name(PAD_KIND_OTHER, FACE_CONFIRM_BOTTOM, BTN_PS));
  TEST_ASSERT_EQUAL('A', padmap_face_letter(PAD_KIND_JOYCON, FACE_CONFIRM_RIGHT, BTN_CROSS));
  TEST_ASSERT_EQUAL(0, padmap_face_letter(PAD_KIND_DUALSENSE, FACE_CONFIRM_BOTTOM, BTN_CROSS));
  TEST_ASSERT_EQUAL(0, padmap_face_letter(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT, BTN_PS));
  TEST_ASSERT_EQUAL_STRING("RIGHT = YES", padmap_layout_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT));
  TEST_ASSERT_EQUAL_STRING("BOTTOM = YES", padmap_layout_name(PAD_KIND_SWITCH_PRO, FACE_CONFIRM_BOTTOM));
  TEST_ASSERT_EQUAL_STRING("RIGHT = YES", padmap_layout_name(PAD_KIND_DUALSENSE, FACE_CONFIRM_RIGHT));
}

static void test_kind_ids_round_trip(void) {
  for (int k = 0; k < PAD_KIND_COUNT; k++) TEST_ASSERT_EQUAL_INT(k, padmap_kind_from_id(padmap_kind_id((pad_kind_t)k)));
  TEST_ASSERT_EQUAL_INT(-1, padmap_kind_from_id("switch2"));
  TEST_ASSERT_EQUAL_INT(-1, padmap_kind_from_id(NULL));
  TEST_ASSERT_EQUAL_STRING("CONTROLLER", padmap_kind_name((pad_kind_t)99));  // out of range: generic
  for (int k = 0; k < PAD_KIND_COUNT; k++)  // NVS keys are "lay_<id>": must fit 15 chars
    TEST_ASSERT_TRUE(4 + strlen(padmap_kind_id((pad_kind_t)k)) <= 15);
}

static void test_features_and_player_leds(void) {
  TEST_ASSERT_TRUE(padmap_has_lightbar(PAD_KIND_DUALSENSE));
  TEST_ASSERT_FALSE(padmap_has_lightbar(PAD_KIND_SWITCH_PRO));
  TEST_ASSERT_FALSE(padmap_has_lightbar(PAD_KIND_JOYCON));
  TEST_ASSERT_EQUAL_HEX8(0x0f, padmap_player_leds(0xff00a0));  // needs you: all four
  TEST_ASSERT_EQUAL_HEX8(0x03, padmap_player_leds(0xff8a00));  // working
  TEST_ASSERT_EQUAL_HEX8(0x07, padmap_player_leds(0x00c83c));  // done
  TEST_ASSERT_EQUAL_HEX8(0x09, padmap_player_leds(0xff2030));  // stopped
  TEST_ASSERT_EQUAL_HEX8(0x01, padmap_player_leds(0x1440ff));  // idle
  TEST_ASSERT_EQUAL_HEX8(0x01, padmap_player_leds(0x101030));
}

// One row per controller look: confirm, back, □ role, △ role.
static void test_golden_button_helper(void) {
  fb_t fb;
  fb_clear(&fb);
  const button_t roles[4] = {BTN_CROSS, BTN_CIRCLE, BTN_SQUARE, BTN_TRIANGLE};
  const rgb_t col[4] = {rgb(90, 170, 255), rgb(255, 90, 106), rgb(255, 111, 216), rgb(60, 220, 130)};
  struct {
    pad_kind_t k;
    face_layout_t l;
  } rows[4] = {{PAD_KIND_DUALSENSE, FACE_CONFIRM_BOTTOM},
               {PAD_KIND_DUALSENSE, FACE_CONFIRM_RIGHT},
               {PAD_KIND_SWITCH_PRO, FACE_CONFIRM_RIGHT},
               {PAD_KIND_SWITCH_PRO, FACE_CONFIRM_BOTTOM}};
  for (int r = 0; r < 4; r++)
    for (int i = 0; i < 4; i++) btn_draw(&fb, 2 + i * 8, 1 + r * 8, rows[r].k, rows[r].l, roles[i], col[i]);
  btn_draw(&fb, 40, 1, PAD_KIND_DUALSENSE, FACE_CONFIRM_BOTTOM, BTN_PS, col[0]);  // non-face role: nothing
  golden_check(&fb, "btn_roles");
}

static void test_stick_navigates_like_a_dpad(void) {
  TEST_ASSERT_EQUAL_UINT32(0, padmap_stick_dirs(0, 0, 0));
  TEST_ASSERT_EQUAL_UINT32(0, padmap_stick_dirs(250, -250, 0));  // inside the dead zone
  TEST_ASSERT_EQUAL_UINT32(BTN_RIGHT, padmap_stick_dirs(400, 0, 0));
  TEST_ASSERT_EQUAL_UINT32(BTN_LEFT, padmap_stick_dirs(-511, 100, 0));
  TEST_ASSERT_EQUAL_UINT32(BTN_UP, padmap_stick_dirs(50, -450, 0));
  TEST_ASSERT_EQUAL_UINT32(BTN_DOWN, padmap_stick_dirs(-80, 512, 0));
  // hysteresis: held past the release point stays on (one press per flick, not a flicker)
  TEST_ASSERT_EQUAL_UINT32(BTN_UP, padmap_stick_dirs(0, -200, BTN_UP));
  TEST_ASSERT_EQUAL_UINT32(0, padmap_stick_dirs(0, -150, BTN_UP));
  // a diagonal keeps the direction it started with
  TEST_ASSERT_EQUAL_UINT32(BTN_UP, padmap_stick_dirs(420, -400, BTN_UP));
  TEST_ASSERT_EQUAL_UINT32(BTN_RIGHT, padmap_stick_dirs(420, -400, 0));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_stick_navigates_like_a_dpad);
  RUN_TEST(test_defaults_nintendo_confirms_right);
  RUN_TEST(test_bottom_layout_is_identity_for_playstation);
  RUN_TEST(test_right_layout_swaps_only_confirm_and_back);
  RUN_TEST(test_switch_system_buttons);
  RUN_TEST(test_names_per_controller);
  RUN_TEST(test_kind_ids_round_trip);
  RUN_TEST(test_features_and_player_leds);
  RUN_TEST(test_golden_button_helper);
  return UNITY_END();
}
