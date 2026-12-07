// READ view (△ on a session's screen): what a session last said — your prompt, Claude's narration between tool
// calls (our PreToolUse hook command's "tidbyt_say"), its final message (Stop) — cleaned for the panel font and
// shown in big letters, scrolling. Cleaning, the said / stale-text rules, the buttons, timing, and goldens.
#include "../harness.h"
#include "core/api_json.h"
#include "core/app_internal.h"
#include "core/claude/said.h"

#define SID "read-0000-4000-8000-000000000001"

static void render_at(const char* name, uint32_t at);

static const session_t* sess(void) { return &app.sessions[session_by_id(SID)]; }

static void say(const char* event, const char* extra) { hook("/hooks", event, SID, "mac-a", extra); }

static void test_clean_maps_typography_and_strips_markdown(void) {
  char out[APP_SAID_MAX];
  said_clean(out, sizeof(out),
             "Merging \xe2\x80\x94 it\xe2\x80\x99s \xe2\x80\x9c" "done\xe2\x80\x9d\xe2\x80\xa6 \xe2\x8f\xba **bold** `code`\n"
             "## Head\n\n  next \xf0\x9f\x8e\x89 a\xe2\x86\x92" "b");
  TEST_ASSERT_EQUAL_STRING("Merging - it's \"done\"... bold code Head next a->b", out);
  said_clean(out, sizeof(out), "   \n\t ");
  TEST_ASSERT_EQUAL_STRING("", out);
  said_clean(out, sizeof(out), NULL);
  TEST_ASSERT_EQUAL_STRING("", out);
}

static void test_clean_is_bounded_and_never_splits_a_character(void) {
  char big[700], out[16];
  for (int i = 0; i < 300; i++) memcpy(big + i * 2, "\xc3\xa9", 2);  // é × 300
  big[600] = 0;
  TEST_ASSERT_EQUAL_UINT(15, said_clean(out, sizeof(out), big));
  TEST_ASSERT_EQUAL_STRING("EEEEEEEEEEEEEEE", out);
  said_clean(out, sizeof(out), "abc\xe2\x80");  // cut mid-character by the hook command's byte limit
  TEST_ASSERT_EQUAL_STRING("abc", out);
  said_clean(out, sizeof(out), "a\x80\xbf" "b\x01" "c");  // stray continuation bytes, a control character
  TEST_ASSERT_EQUAL_STRING("abc", out);
  for (size_t i = 0; out[i]; i++) TEST_ASSERT_TRUE((unsigned char)out[i] < 0x80);
}

static void test_key_is_the_same_whichever_way_the_text_came(void) {
  char a[APP_SAID_MAX], b[APP_SAID_MAX];
  said_clean(a, sizeof(a), "It\xe2\x80\x99s \"done\"\nnow");  // Stop: raw
  said_clean(b, sizeof(b), "it's 'done' now");               // the hook command: " → ', \n → space
  TEST_ASSERT_EQUAL_UINT32(said_key(a), said_key(b));
  said_clean(b, sizeof(b), "it's 'done' later");
  TEST_ASSERT_NOT_EQUAL(said_key(a), said_key(b));
}

static void test_prompt_then_narration_then_final_message(void) {
  say("UserPromptSubmit", "\"prompt\":\"merge the branches please\"");
  TEST_ASSERT_EQUAL(SAID_YOU, sess()->said_by);
  TEST_ASSERT_EQUAL_STRING("merge the branches please", sess()->said);
  // PreToolUse brings the transcript's latest text: last turn's (nothing yet) → shown, it's new to us
  now += 1000;
  say("PreToolUse", "\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"git merge x\"},"
                    "\"tidbyt_say\":\"Merging the reset-button branch; combining both sides.\"");
  TEST_ASSERT_EQUAL(SAID_CLAUDE, sess()->said_by);
  TEST_ASSERT_EQUAL_STRING("Merging the reset-button branch; combining both sides.", sess()->said);
  uint32_t at = sess()->said_ms;
  TEST_ASSERT_EQUAL_UINT32(now, at);
  now += 1000;  // the next tool call, nothing new said: the text (and its scroll) stay put
  say("PreToolUse", "\"tool_name\":\"Read\",\"tool_input\":{\"file_path\":\"/x\"},"
                    "\"tidbyt_say\":\"Merging the reset-button branch; combining both sides.\"");
  TEST_ASSERT_EQUAL_UINT32(at, sess()->said_ms);
  // a subagent's tool calls never change it
  say("PreToolUse", "\"agent_id\":\"ag1\",\"tool_name\":\"Grep\",\"tidbyt_say\":\"subagent words\"");
  TEST_ASSERT_EQUAL_STRING("Merging the reset-button branch; combining both sides.", sess()->said);
  // the final message
  now += 1000;
  say("Stop", "\"last_assistant_message\":\"All merged. Tests pass \xe2\x80\x94 **ready** to flash.\"");
  TEST_ASSERT_EQUAL(SAID_CLAUDE, sess()->said_by);
  TEST_ASSERT_EQUAL_STRING("All merged. Tests pass - ready to flash.", sess()->said);
  // next turn: your prompt; the first tool call still carries the old final message (it's last in the
  // transcript, as the hook command cleaned it) → ignored, your prompt stays until Claude says something new
  now += 1000;
  say("UserPromptSubmit", "\"prompt\":\"flash it\"");
  say("PreToolUse", "\"tool_name\":\"Bash\",\"tidbyt_say\":\"All merged. Tests pass \xe2\x80\x94 **ready** to flash.\"");
  TEST_ASSERT_EQUAL(SAID_YOU, sess()->said_by);
  TEST_ASSERT_EQUAL_STRING("flash it", sess()->said);
  say("PreToolUse", "\"tool_name\":\"Bash\",\"tidbyt_say\":\"Flashing now.\"");
  TEST_ASSERT_EQUAL_STRING("Flashing now.", sess()->said);
  // events that carry no words leave it alone
  say("PostToolUse", "\"tool_name\":\"Bash\"");
  say("Notification", "\"message\":\"Claude needs your permission\"");
  TEST_ASSERT_EQUAL_STRING("Flashing now.", sess()->said);
}

static void test_triangle_opens_read_circle_leaves_and_prompts_come_back_to_it(void) {
  press(BTN_TRIANGLE, 0);  // no session: nothing to read
  TEST_ASSERT_FALSE(app.read_mode);
  say("UserPromptSubmit", "\"prompt\":\"go\"");
  press(BTN_TRIANGLE, 0);
  TEST_ASSERT_TRUE(app.read_mode);
  TEST_ASSERT_EQUAL_UINT32(now, app.read_since);
  press(BTN_UP, 0);
  TEST_ASSERT_EQUAL_UINT8(2, app.set.text_speed);
  TEST_ASSERT_EQUAL_STRING("SPEED FAST", app.hint);
  press(BTN_UP, 0);
  TEST_ASSERT_EQUAL_UINT8(2, app.set.text_speed);  // stays at the top
  press(BTN_DOWN, 0);
  press(BTN_DOWN, 0);
  press(BTN_DOWN, 0);
  TEST_ASSERT_EQUAL_UINT8(0, app.set.text_speed);
  press(BTN_CIRCLE, 0);  // ○ = back to the normal screen, not the menu
  TEST_ASSERT_FALSE(app.read_mode);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  press(BTN_TRIANGLE, 0);
  press(BTN_TRIANGLE, 0);  // △ again also leaves
  TEST_ASSERT_FALSE(app.read_mode);
  press(BTN_TRIANGLE, 0);
  // a permission prompt takes over; answering it comes back to READ
  post("/hooks/decide", "permission_request_bash", "mac-a");
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  press(BTN_CROSS, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_TRUE(app.read_mode);
  // PS menu and back: still READ
  press(BTN_PS, 0);
  TEST_ASSERT_EQUAL(VIEW_MENU, app.view);
  press(BTN_CIRCLE, 0);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_TRUE(app.read_mode);
}

static menu_kind_t pick(menu_kind_t kind) {  // move the PS menu cursor to the row of `kind`, press ✕
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX), at = -1;
  for (int i = 0; i < n; i++)
    if (items[i].kind == kind && at < 0) at = i;
  TEST_ASSERT_TRUE_MESSAGE(at >= 0, "menu row not found");
  app.menu_cursor = at;
  press(BTN_CROSS, 0);
  return kind;
}

static void test_ps_menu_open_big_goes_straight_to_read(void) {
  say("UserPromptSubmit", "\"prompt\":\"go\"");
  press(BTN_PS, 0);
  pick(MENU_SESSION);  // → its submenu: OPEN · OPEN BIG · STOP · MODE · NICKNAME
  menu_item_t items[APP_MENU_MAX];
  int n = app_menu_items(&app, items, APP_MENU_MAX);
  TEST_ASSERT_TRUE(n >= 2);
  TEST_ASSERT_EQUAL(MENU_SESSION_OPEN, items[0].kind);
  TEST_ASSERT_EQUAL(MENU_SESSION_OPEN_BIG, items[1].kind);
  render_at("read_menu_open_big", now);
  pick(MENU_SESSION_OPEN_BIG);
  TEST_ASSERT_EQUAL(VIEW_HOME, app.view);
  TEST_ASSERT_TRUE(app.read_mode);
  TEST_ASSERT_EQUAL_UINT32(now, app.read_since);
  press(BTN_PS, 0);  // and OPEN is the normal screen again
  pick(MENU_SESSION);
  pick(MENU_SESSION_OPEN);
  TEST_ASSERT_FALSE(app.read_mode);
}

static void test_scroll_holds_then_moves_one_frame_at_a_time_and_loops(void) {
  TEST_ASSERT_EQUAL_INT(0, claude_read_offset(60, 99999, 1));  // fits: never moves
  int tw = 400;
  TEST_ASSERT_EQUAL_INT(0, claude_read_offset(tw, 0, 1));
  TEST_ASSERT_EQUAL_INT(0, claude_read_offset(tw, APP_READ_PAUSE_MS - 1, 1));
  TEST_ASSERT_EQUAL_INT(0, claude_read_offset(tw, APP_READ_PAUSE_MS + 24, 1));
  TEST_ASSERT_EQUAL_INT(1, claude_read_offset(tw, APP_READ_PAUSE_MS + 25, 1));  // normal: 1 px per 25 ms frame
  TEST_ASSERT_EQUAL_INT(40, claude_read_offset(tw, APP_READ_PAUSE_MS + 1000, 1));
  TEST_ASSERT_EQUAL_INT(20, claude_read_offset(tw, APP_READ_PAUSE_MS + 1000, 0));  // slow
  TEST_ASSERT_EQUAL_INT(80, claude_read_offset(tw, APP_READ_PAUSE_MS + 1000, 2));  // fast
  // one lap = pause + (text + gap) px; then it starts over (with the pause)
  uint32_t lap = APP_READ_PAUSE_MS + (uint32_t)(tw + 40) * 25;
  TEST_ASSERT_EQUAL_INT(tw + 39, claude_read_offset(tw, lap - 1, 1));
  TEST_ASSERT_EQUAL_INT(0, claude_read_offset(tw, lap, 1));
  TEST_ASSERT_EQUAL_INT(0, claude_read_offset(tw, lap + APP_READ_PAUSE_MS - 1, 1));
}

static void render_at(const char* name, uint32_t at) {
  fb_t fb;
  app_render(&app, &fb, at);
  golden_check(&fb, name);
}

static void test_goldens(void) {
  hook("/hooks", "SessionStart", SID, "mac-a", "\"cwd\":\"/x/hdk\"");
  say("UserPromptSubmit", "\"prompt\":\"merge the reset button branch\"");
  render_at("read_home_hint", now + 2000);  // the session screen names △ READ in its footer
  press(BTN_TRIANGLE, 0);
  render_at("read_you", now + 2000);
  now += 5000;
  say("PreToolUse", "\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"git merge feat/reset-presses\"},"
                    "\"tidbyt_say\":\"Merging the reset-button branch; combining both sides of three small overlaps.\"");
  render_at("read_claude_fading_in", now + APP_READ_FADE_MS / 2);
  render_at("read_claude_start", now + 1000);
  render_at("read_claude_scrolled", now + APP_READ_PAUSE_MS + 25 * 120);
  // a second session and a waiting prompt: the header blinks "1!", the footer says 1/2
  hook("/hooks", "UserPromptSubmit", "other-session", "mac-b", "\"cwd\":\"/x/web\",\"prompt\":\"hi\"");
  hook("/hooks/decide", "PermissionRequest", SID, "mac-a",
       "\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"git push\"}");
  TEST_ASSERT_EQUAL(VIEW_PROMPT, app.view);
  press(BTN_CIRCLE, 0);  // back from the prompt (it stays waiting): READ again
  TEST_ASSERT_TRUE(app.read_mode);
  render_at("read_waiting_two_sessions", now + 2000);
  // nothing said yet: what it's doing, dimmer
  app_clear(&app, &fx);
  hook("/hooks", "PreToolUse", "fresh", "mac-a",
       "\"cwd\":\"/x/hdk\",\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"pio test\",\"description\":\"Run unit tests\"}");
  app.read_mode = true;
  render_at("read_nothing_said_yet", now + 2000);
}

static void test_state_json_has_the_words_and_the_mode(void) {
  say("UserPromptSubmit", "\"prompt\":\"hello there\"");
  press(BTN_TRIANGLE, 0);
  char* js = api_state_json(&app);
  cJSON* r = cJSON_Parse(js);
  TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(r, "read_mode")));
  cJSON* s0 = cJSON_GetArrayItem(cJSON_GetObjectItem(r, "sessions"), 0);
  TEST_ASSERT_EQUAL_STRING("hello there", cJSON_GetObjectItem(s0, "said")->valuestring);
  TEST_ASSERT_EQUAL_STRING("you", cJSON_GetObjectItem(s0, "said_by")->valuestring);
  cJSON_Delete(r);
  free(js);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_clean_maps_typography_and_strips_markdown);
  RUN_TEST(test_clean_is_bounded_and_never_splits_a_character);
  RUN_TEST(test_key_is_the_same_whichever_way_the_text_came);
  RUN_TEST(test_prompt_then_narration_then_final_message);
  RUN_TEST(test_triangle_opens_read_circle_leaves_and_prompts_come_back_to_it);
  RUN_TEST(test_ps_menu_open_big_goes_straight_to_read);
  RUN_TEST(test_scroll_holds_then_moves_one_frame_at_a_time_and_loops);
  RUN_TEST(test_goldens);
  RUN_TEST(test_state_json_has_the_words_and_the_mode);
  return UNITY_END();
}
