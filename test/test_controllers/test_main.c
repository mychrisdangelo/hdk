// Switch / DualSense controller mapping, labels and CONTROLLER SETTINGS (moved from test_app when merging).
#include "../harness.h"
#include "core/padmap.h"

static void pad_press(pad_kind_t k, button_t raw) { app_on_pad_press(&app, k, raw, raw, now, &fx); }

static void connect_pad(pad_kind_t k, const char* name) {
  app.pad.kind = (uint8_t)k;
  app.pad.connected = true;
  snprintf(app.pad_name, sizeof(app.pad_name), "%s", name);
}

static const fx_t* find_fx(fx_kind_t k) {
  for (int i = 0; i < fx.n; i++)
    if (fx.v[i].kind == k) return &fx.v[i];
  return NULL;
}

static void open_padset(void) {
  press(BTN_PS, 0);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX), at = -1;
  for (int i = 0; i < n; i++) if (items[i].kind == MENU_APP_PADSET) at = i;
  TEST_ASSERT_TRUE(at >= 0);
  app.menu_cursor = at;
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_PADSET, app.view);
}

static void test_switch_a_confirms_and_b_goes_back_by_default(void) {
  connect_pad(PAD_KIND_SWITCH_PRO, "Pro Controller");
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  pad_press(PAD_KIND_SWITCH_PRO, BTN_CROSS);  // physical bottom = Nintendo B = back: the prompt stays waiting
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_NULL(reply_for(id));
  pad_press(PAD_KIND_SWITCH_PRO, BTN_CIRCLE);  // physical right = Nintendo A = confirm: reopens the prompt
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  pad_press(PAD_KIND_SWITCH_PRO, BTN_CIRCLE);  // A again presses YES
  TEST_ASSERT_NOT_NULL(reply_for(id));
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
}

static void test_dualsense_presses_are_unchanged(void) {
  uint32_t id = post("/hooks/decide", "permission_request_bash", "mac-a");
  pad_press(PAD_KIND_DUALSENSE, BTN_CROSS);
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
}

static void test_switch_home_capture_and_joycon_menu(void) {
  pad_press(PAD_KIND_SWITCH_PRO, BTN_PS);  // Home → menu
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  pad_press(PAD_KIND_SWITCH_PRO, BTN_MUTE);  // Capture acts as Create: the controller test shortcut
  TEST_ASSERT_EQUAL(VIEW_DIAG, app.view);
  pad_press(PAD_KIND_SWITCH_PRO, BTN_CREATE);  // − too
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  pad_press(PAD_KIND_JOYCON, BTN_CREATE);  // sideways Joy-Con: Home (R) / − (L) arrive as Create → menu
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
}

static void test_r2_chord_survives_the_mapping(void) {
  uint32_t id = post("/hooks/decide", "permission_request_write", "mac-a");
  app_on_pad_press(&app, PAD_KIND_SWITCH_PRO, BTN_CIRCLE, BTN_CIRCLE | BTN_R2, now, &fx);  // ZR + A = ALWAYS
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(id)));
  TEST_ASSERT_NOT_NULL(strstr(reply_for(id)->body, "updatedPermissions"));
}

static void test_controller_settings_toggle_saves_per_kind(void) {
  connect_pad(PAD_KIND_SWITCH_PRO, "Pro Controller");
  open_padset();
  render_golden("padset_switch_nintendo");
  fx_free(&fx);
  press(BTN_CROSS, 0);  // confirm doesn't toggle here (it would move under your thumb): only ←/→ and △
  TEST_ASSERT_NULL(find_fx(FX_PAD_LAYOUT));
  pad_press(PAD_KIND_SWITCH_PRO, BTN_RIGHT);
  const fx_t* f = find_fx(FX_PAD_LAYOUT);
  TEST_ASSERT_NOT_NULL(f);
  TEST_ASSERT_EQUAL_INT(PAD_KIND_SWITCH_PRO, f->pad_kind);
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_BOTTOM, f->face_layout);
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_BOTTOM, app_face_layout(&app, PAD_KIND_SWITCH_PRO));
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_BOTTOM, app_face_layout(&app, PAD_KIND_DUALSENSE));  // other kinds untouched
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_RIGHT, app_face_layout(&app, PAD_KIND_JOYCON));
  render_golden("padset_switch_playstation");
  pad_press(PAD_KIND_SWITCH_PRO, BTN_CIRCLE);  // PLAYSTATION style: A (right) is back now
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  press(BTN_PS, 0);
  pad_press(PAD_KIND_SWITCH_PRO, BTN_CROSS);  // B (bottom) now confirms: opens the selected row
  TEST_ASSERT_NOT_EQUAL(VIEW_MENU, app.view);
  // △ flips back; a saved setting loads without emitting anything
  open_padset();
  fx_free(&fx);
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_RIGHT, app_face_layout(&app, PAD_KIND_SWITCH_PRO));
  TEST_ASSERT_NOT_NULL(find_fx(FX_PAD_LAYOUT));
  fx_free(&fx);
  app_set_face_layout(&app, PAD_KIND_DUALSENSE, FACE_CONFIRM_RIGHT);  // shell at boot: NVS said "Japan"
  TEST_ASSERT_EQUAL_INT(0, fx.n);
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_RIGHT, app_face_layout(&app, PAD_KIND_DUALSENSE));
  app_set_face_layout(&app, (pad_kind_t)42, FACE_CONFIRM_RIGHT);  // garbage from NVS is ignored
}

static void test_controller_settings_without_a_controller(void) {
  open_padset();
  render_golden("padset_dualsense_none");
  press(BTN_LEFT, 0);  // still settable (the sim / API) for the kind the labels follow
  TEST_ASSERT_EQUAL_INT(FACE_CONFIRM_RIGHT, app_face_layout(&app, PAD_KIND_DUALSENSE));
  render_golden("padset_dualsense_japan");  // ○ confirms: the shapes swap places on screen
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
}

// Text outside the LEDs (the web page, the connect script) names the buttons of the controller in use: PS by default.
static void test_button_labels_for_the_page_and_the_connect_script(void) {
  TEST_ASSERT_EQUAL_STRING("\xe2\x9c\x95", app_button_label(&app, BTN_CROSS));  // ✕ before any controller
  TEST_ASSERT_EQUAL_STRING("\xe2\x97\x8b", app_button_label(&app, BTN_CIRCLE));  // ○
  connect_pad(PAD_KIND_SWITCH_PRO, "Pro Controller");
  TEST_ASSERT_EQUAL_STRING("A", app_button_label(&app, BTN_CROSS));
  TEST_ASSERT_EQUAL_STRING("B", app_button_label(&app, BTN_CIRCLE));
  app.pad.connected = false;  // asleep: still the Switch names
  TEST_ASSERT_EQUAL_STRING("A", app_button_label(&app, BTN_CROSS));
}

static void test_labels_follow_the_switch_controller(void) {
  connect_pad(PAD_KIND_SWITCH_PRO, "Pro Controller");
  render_golden("claude_empty_switch");  // HOME = MENU
  post("/hooks", "user_prompt_submit", "mac-a");
  post("/hooks", "pre_tool_use_bash", "mac-a");
  open_stop();
  TEST_ASSERT_EQUAL(VIEW_STOP, app.view);
  render_golden("claude_stop_confirm_switch");  // A STOP · B BACK
  press(BTN_CIRCLE, 0);
  press(BTN_CROSS, 0);  // working, nothing waiting: the tip names the menu role's button
  TEST_ASSERT_EQUAL_STRING("HOME = MENU", app.hint);
  post("/hooks", "stop", "mac-a");
  app.pad.connected = false;  // asleep: the labels stay on the last controller
  render_golden("claude_home_switch_hint");
  // the pairing app names △'s button too
  press(BTN_PS, 0);
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  for (int i = 0; i < n; i++) if (items[i].kind == MENU_APP_PAIR) app.menu_cursor = i;
  press(BTN_CROSS, 0);
  press(BTN_TRIANGLE, 0);
  render_golden("pair_forget_confirm_switch");
}

static void test_state_reports_the_controller(void) {
  connect_pad(PAD_KIND_SWITCH_PRO, "Pro Controller");
  uint32_t id = request_trusted("GET", "/api/v1/state", NULL);
  cJSON* r = parse(reply_for(id));
  cJSON* c = cJSON_GetObjectItem(r, "controller");
  TEST_ASSERT_EQUAL_STRING("switch_pro", cJSON_GetObjectItem(c, "kind")->valuestring);
  TEST_ASSERT_EQUAL_STRING("RIGHT = YES", cJSON_GetObjectItem(c, "layout")->valuestring);
  TEST_ASSERT_EQUAL_STRING("A", cJSON_GetObjectItem(c, "confirm")->valuestring);
  TEST_ASSERT_EQUAL_STRING("B", cJSON_GetObjectItem(c, "back")->valuestring);
  TEST_ASSERT_EQUAL_STRING("HOME", cJSON_GetObjectItem(c, "menu")->valuestring);
  TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(c, "connected")));
  cJSON_Delete(r);
  // API presses stay roles whatever the controller: "cross" is confirm
  uint32_t pid = post("/hooks/decide", "permission_request_bash", "mac-a");
  request_trusted("POST", "/api/v1/input", "{\"button\":\"cross\"}");
  TEST_ASSERT_EQUAL_STRING("allow", behavior(reply_for(pid)));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_switch_a_confirms_and_b_goes_back_by_default);
  RUN_TEST(test_dualsense_presses_are_unchanged);
  RUN_TEST(test_switch_home_capture_and_joycon_menu);
  RUN_TEST(test_r2_chord_survives_the_mapping);
  RUN_TEST(test_controller_settings_toggle_saves_per_kind);
  RUN_TEST(test_controller_settings_without_a_controller);
  RUN_TEST(test_labels_follow_the_switch_controller);
  RUN_TEST(test_button_labels_for_the_page_and_the_connect_script);
  RUN_TEST(test_state_reports_the_controller);
  return UNITY_END();
}
