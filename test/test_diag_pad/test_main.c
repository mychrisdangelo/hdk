// Diagnostics → Controller view: behaviour + golden frames.
#include <unity.h>

#include "../golden.h"
#include "core/ui/view_diag_pad.h"

static fb_t fb;
static pad_state_t pad;
static diag_status_t st;

void setUp(void) {
  memset(&pad, 0, sizeof(pad));
  memset(&st, 0, sizeof(st));
  pad.connected = true;
  pad.battery = 200;
}
void tearDown(void) {}

static int is_bright(int x, int y) {
  rgb_t c = fb_get(&fb, x, y);
  return c.r > 100 || c.g > 100 || c.b > 100;
}

static void test_cross_lights_only_when_pressed(void) {
  view_diag_pad(&fb, &pad, &st, 0);
  TEST_ASSERT_FALSE(is_bright(54, 21));
  pad.buttons = BTN_CROSS;
  view_diag_pad(&fb, &pad, &st, 0);
  TEST_ASSERT_TRUE(is_bright(54, 21));
  TEST_ASSERT_FALSE(is_bright(54, 13));  // triangle stays dim
}

static void test_bt_dot_blinks_while_scanning_and_is_solid_when_connected(void) {
  pad.connected = false;
  view_diag_pad(&fb, &pad, &st, 0);
  int a = is_bright(3, 0);
  view_diag_pad(&fb, &pad, &st, 250);
  int b = is_bright(3, 0);
  TEST_ASSERT_NOT_EQUAL(a, b);
  pad.connected = true;
  view_diag_pad(&fb, &pad, &st, 0);
  TEST_ASSERT_TRUE(is_bright(3, 0));
  view_diag_pad(&fb, &pad, &st, 250);
  TEST_ASSERT_TRUE(is_bright(3, 0));
}

static void test_stick_dot_follows_axis(void) {
  pad.lx = 511;
  pad.ly = -512;  // up-right
  view_diag_pad(&fb, &pad, &st, 0);
  rgb_t c = fb_get(&fb, 24 + 3, 21 - 4);
  TEST_ASSERT_EQUAL_UINT8(255, c.r);  // yellow dot moved to upper-right
  TEST_ASSERT_FALSE(is_bright(24, 21));
}

static void test_report_rate_bar_clamps(void) {
  st.report_hz = 10000;
  view_diag_pad(&fb, &pad, &st, 0);
  TEST_ASSERT_TRUE(fb_get(&fb, 63, 31).b > 0);
}

static void test_golden_idle(void) {
  view_diag_pad(&fb, &pad, &st, 0);
  golden_check(&fb, "diag_pad_idle");
}

static void test_golden_busy(void) {
  pad.buttons = BTN_CROSS | BTN_L1 | BTN_UP | BTN_R3;
  pad.lx = 400; pad.ly = -300; pad.rx = -200; pad.ry = 450;
  pad.l2 = 512; pad.r2 = 1023;
  st.wifi_up = true; st.http_active = true; st.report_hz = 396;
  view_diag_pad(&fb, &pad, &st, 0);
  golden_check(&fb, "diag_pad_busy");
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_cross_lights_only_when_pressed);
  RUN_TEST(test_bt_dot_blinks_while_scanning_and_is_solid_when_connected);
  RUN_TEST(test_stick_dot_follows_axis);
  RUN_TEST(test_report_rate_bar_clamps);
  RUN_TEST(test_golden_idle);
  RUN_TEST(test_golden_busy);
  return UNITY_END();
}
