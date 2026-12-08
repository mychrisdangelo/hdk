// READ view (△ on a session's screen): what a session last said — your prompt, Claude's narration between tool
// calls (our PreToolUse hook command's "tidbyt_say"), its final message (Stop) — cleaned for the panel font and
// shown as a teleprompter: word-wrapped rows scrolling up. Cleaning, the said / stale-text rules, the buttons, timing, and goldens.
#include "../harness.h"
#include "core/api_json.h"
#include "core/app_internal.h"
#include "core/claude/said.h"
#include "core/jsontrim.h"
#include "core/ui/text.h"
#include "core/util.h"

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

static void test_prompt_and_claudes_words_are_both_kept(void) {
  say("UserPromptSubmit", "\"prompt\":\"merge the branches please\"");
  TEST_ASSERT_EQUAL_STRING("merge the branches please", sess()->you);
  TEST_ASSERT_EQUAL_UINT32(now, sess()->you_ms);
  TEST_ASSERT_EQUAL_STRING("", sess()->said);
  // PreToolUse brings the transcript's latest text: last turn's (nothing yet) → shown, it's new to us
  now += 1000;
  say("PreToolUse", "\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"git merge x\"},"
                    "\"tidbyt_say\":\"Merging the reset-button branch; combining both sides.\"");
  TEST_ASSERT_EQUAL_STRING("Merging the reset-button branch; combining both sides.", sess()->said);
  TEST_ASSERT_EQUAL_STRING("merge the branches please", sess()->you);  // your prompt stays too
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
  TEST_ASSERT_EQUAL_STRING("All merged. Tests pass - ready to flash.", sess()->said);
  // next turn: your prompt replaces yours, Claude's last reply stays (the user: "it's just showing 'yes' from me");
  // the first tool call still carries the old final message (last in the transcript) → nothing changes
  now += 1000;
  uint32_t reply_at = sess()->said_ms;
  say("UserPromptSubmit", "\"prompt\":\"yes\"");
  say("PreToolUse", "\"tool_name\":\"Bash\",\"tidbyt_say\":\"All merged. Tests pass \xe2\x80\x94 **ready** to flash.\"");
  TEST_ASSERT_EQUAL_STRING("yes", sess()->you);
  TEST_ASSERT_EQUAL_STRING("All merged. Tests pass - ready to flash.", sess()->said);
  TEST_ASSERT_EQUAL_UINT32(reply_at, sess()->said_ms);
  say("PreToolUse", "\"tool_name\":\"Bash\",\"tidbyt_say\":\"Flashing now.\"");
  TEST_ASSERT_EQUAL_STRING("Flashing now.", sess()->said);
  TEST_ASSERT_EQUAL_STRING("yes", sess()->you);
  // events that carry no words leave both alone
  say("PostToolUse", "\"tool_name\":\"Bash\"");
  say("Notification", "\"message\":\"Claude needs your permission\"");
  TEST_ASSERT_EQUAL_STRING("Flashing now.", sess()->said);
  TEST_ASSERT_EQUAL_STRING("yes", sess()->you);
}

// The Stop hook's last_assistant_message is often long: the WiFi path (core/jsontrim, as the sim's HTTP shell) and
// the USB bridge cut long strings to 1024 chars + "…[+N]". READ keeps the first 255 — the start always survives.
static void test_a_long_final_message_survives_trimming(void) {
  static char body[12000], msg[8001];
  for (int i = 0; i < 8000; i++) msg[i] = (char)('a' + i % 26);
  msg[8000] = 0;
  memcpy(msg, "Done. ", 6);
  snprintf(body, sizeof(body), "{\"hook_event_name\":\"Stop\",\"session_id\":\"%s\",\"cwd\":\"/x/proj\","
           "\"last_assistant_message\":\"%s\"}", SID, msg);
  size_t n = hook_body_compact(body, strlen(body), JSONTRIM_DEFAULT_MAX_FIELD, NULL);
  TEST_ASSERT_TRUE(n < 2000);
  body[n] = 0;
  post_json("/hooks", body, "mac-a");
  TEST_ASSERT_EQUAL_UINT(APP_SAID_MAX - 1, strlen(sess()->said));
  TEST_ASSERT_EQUAL_INT(0, strncmp(sess()->said, "Done. ", 6));
  TEST_ASSERT_EQUAL_INT(0, strncmp(sess()->said + 6, msg + 6, APP_SAID_MAX - 1 - 6));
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

static void test_scroll_holds_then_creeps_up_one_px_and_loops(void) {
  int fade;
  TEST_ASSERT_EQUAL_INT(0, claude_read_scroll(23, 0, false, 99999, 1, &fade));  // three rows fit: never moves
  TEST_ASSERT_EQUAL_INT(100, fade);
  int h = 8 * 8 - 1, range = h - 23;  // eight rows: 40 px to scroll (five rows of 8)
  TEST_ASSERT_EQUAL_INT(0, claude_read_scroll(h, 0, false, 0, 1, NULL));
  TEST_ASSERT_EQUAL_INT(0, claude_read_scroll(h, 0, false, APP_READ_HOLD_START_MS - 1, 1, NULL));
  TEST_ASSERT_EQUAL_INT(0, claude_read_scroll(h, 0, false, APP_READ_HOLD_START_MS + 124, 1, NULL));
  TEST_ASSERT_EQUAL_INT(1, claude_read_scroll(h, 0, false, APP_READ_HOLD_START_MS + 125, 1, NULL));  // 8 px/s
  TEST_ASSERT_EQUAL_INT(8, claude_read_scroll(h, 0, false, APP_READ_HOLD_START_MS + 1000, 1, NULL));
  TEST_ASSERT_EQUAL_INT(5, claude_read_scroll(h, 0, false, APP_READ_HOLD_START_MS + 1000, 0, NULL));   // slow 5
  TEST_ASSERT_EQUAL_INT(20, claude_read_scroll(h, 0, false, APP_READ_HOLD_START_MS + 1000, 2, NULL));  // fast 20
  // the last rows hold at the end, fading out just before the lap restarts
  uint32_t lap = APP_READ_HOLD_START_MS + (uint32_t)range * 125 + APP_READ_HOLD_END_MS;
  TEST_ASSERT_EQUAL_INT(range, claude_read_scroll(h, 0, false, lap - APP_READ_HOLD_END_MS, 1, &fade));
  TEST_ASSERT_EQUAL_INT(100, fade);
  TEST_ASSERT_EQUAL_INT(range, claude_read_scroll(h, 0, false, lap - 1, 1, &fade));
  TEST_ASSERT_TRUE(fade < 5);
  TEST_ASSERT_EQUAL_INT(0, claude_read_scroll(h, 0, false, lap, 1, &fade));  // and the first rows fade back in
  TEST_ASSERT_EQUAL_INT(0, fade);
  TEST_ASSERT_EQUAL_INT(0, claude_read_scroll(h, 0, false, lap + APP_READ_HOLD_START_MS - 1, 1, &fade));
  TEST_ASSERT_EQUAL_INT(100, fade);
}

static void test_scroll_stops_on_claudes_first_row_and_can_start_there(void) {
  int h = 10 * 8 - 1, part = 2 * 8;  // your prompt (one row) + the rule, then Claude's eight rows
  uint32_t to_part = APP_READ_HOLD_START_MS + 16 * 125;
  TEST_ASSERT_EQUAL_INT(15, claude_read_scroll(h, part, false, to_part - 1, 1, NULL));
  TEST_ASSERT_EQUAL_INT(16, claude_read_scroll(h, part, false, to_part, 1, NULL));  // Claude's first row on top
  TEST_ASSERT_EQUAL_INT(16, claude_read_scroll(h, part, false, to_part + APP_READ_HOLD_START_MS - 1, 1, NULL));
  TEST_ASSERT_EQUAL_INT(17, claude_read_scroll(h, part, false, to_part + APP_READ_HOLD_START_MS + 125, 1, NULL));
  // Claude's words changed last: start right there, held, then on (your prompt comes round next lap)
  TEST_ASSERT_EQUAL_INT(16, claude_read_scroll(h, part, true, 0, 1, NULL));
  TEST_ASSERT_EQUAL_INT(16, claude_read_scroll(h, part, true, APP_READ_HOLD_START_MS - 1, 1, NULL));
  TEST_ASSERT_EQUAL_INT(17, claude_read_scroll(h, part, true, APP_READ_HOLD_START_MS + 125, 1, NULL));
  // a stop at (or past) the end is just the end hold
  TEST_ASSERT_EQUAL_INT(claude_read_scroll(30, 0, false, 5000, 1, NULL), claude_read_scroll(30, 24, false, 5000, 1, NULL));
}

static void test_script_is_your_prompt_a_rule_then_claudes_words(void) {
  read_row_t rows[64];
  int part = -1;
  static session_t blank;  // nothing said, nothing doing
  TEST_ASSERT_EQUAL_INT(0, claude_read_script(&blank, rows, 64, &part));
  say("UserPromptSubmit", "\"prompt\":\"yes\"");
  int n = claude_read_script(sess(), rows, 64, &part);
  TEST_ASSERT_EQUAL_INT(1, n);  // only yours: no rule
  TEST_ASSERT_EQUAL_INT(0, part);
  TEST_ASSERT_EQUAL(0, rows[0].part);
  say("Stop", "\"last_assistant_message\":\"Pushed to main. CI is green.\"");
  n = claude_read_script(sess(), rows, 64, &part);
  TEST_ASSERT_EQUAL_INT(1 + 1 + 3, n);  // YES · rule · PUSHED TO / MAIN. CI IS / GREEN.
  TEST_ASSERT_EQUAL(1, rows[1].part);
  TEST_ASSERT_EQUAL(2, rows[2].part);
  TEST_ASSERT_EQUAL_INT(16, part);
  TEST_ASSERT_EQUAL_INT(0, strncmp(rows[2].text, "Pushed to", rows[2].len));
  // bounded: never more rows than asked for
  TEST_ASSERT_TRUE(claude_read_script(sess(), rows, 3, &part) <= 3);
}

static void test_wrap_breaks_at_spaces_or_hyphens_and_cuts_only_words_too_long(void) {
  uint16_t st[16];
  uint8_t ln[16];
  const char* t = "MERGING THE RESET-BUTTON BRANCH NOW";
  int n = text_wrap_big(t, 61, false, st, ln, 16);
  for (int i = 0; i < n; i++) {
    TEST_ASSERT_TRUE(text_width_big(t + st[i], ln[i], false) <= 61);
    TEST_ASSERT_NOT_EQUAL(' ', t[st[i]]);
    TEST_ASSERT_NOT_EQUAL(' ', t[st[i] + ln[i] - 1]);
    if (i + 1 < n) TEST_ASSERT_TRUE(t[st[i] + ln[i]] == ' ' || t[st[i] + ln[i] - 1] == '-');  // at a space or a hyphen
  }
  TEST_ASSERT_EQUAL_INT(11, ln[0]);
  TEST_ASSERT_EQUAL_INT(0, strncmp(t + st[0], "MERGING THE", ln[0]));
  // a word wider than the row is cut, never loops forever
  const char* w = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
  n = text_wrap_big(w, 61, false, st, ln, 16);
  TEST_ASSERT_TRUE(n >= 4);
  int total = 0;
  for (int i = 0; i < n; i++) total += ln[i];
  TEST_ASSERT_EQUAL_INT(40, total);
  TEST_ASSERT_EQUAL_INT(0, text_wrap_big("   ", 61, false, st, ln, 16));
  TEST_ASSERT_EQUAL_INT(2, text_wrap_big(t, 61, false, st, ln, 2));  // bounded by max
}

static void test_title_is_the_spinner_word_never_the_name(void) {
  session_t s;
  memset(&s, 0, sizeof(s));
  char b[24];
  str_copy(s.project, sizeof(s.project), "hdk");
  str_copy(s.focus, sizeof(s.focus), "TESTS");
  s.status = SESS_THINKING;
  s.turn_ms = 1234;
  const char* t = claude_read_title(&s, b, sizeof(b));
  TEST_ASSERT_TRUE(strstr(t, "...") != NULL);  // "CHURNING..." like the terminal
  TEST_ASSERT_TRUE(strstr(t, "TESTS") == NULL && strstr(t, "hdk") == NULL);
  TEST_ASSERT_EQUAL_STRING(t, claude_read_title(&s, b, sizeof(b)));  // stable for the turn
  s.status = SESS_NEEDS_YOU;
  TEST_ASSERT_EQUAL_STRING("NEEDS YOU", claude_read_title(&s, b, sizeof(b)));
  s.status = SESS_DONE;
  TEST_ASSERT_EQUAL_STRING("DONE", claude_read_title(&s, b, sizeof(b)));
  s.status = SESS_IDLE;
  TEST_ASSERT_EQUAL_STRING("READY", claude_read_title(&s, b, sizeof(b)));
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
  render_at("read_claude_sliding_in", now + APP_READ_SLIDE_MS / 2);
  render_at("read_claude_start", now + 1000);  // Claude's words changed last: they're on top, YOU's above
  render_at("read_claude_scrolling", now + APP_READ_HOLD_START_MS + 125 * 4);  // mid-row: edges dimmed
  {  // the last rows, held at the end of the lap
    read_row_t rows[64];
    int part, h = claude_read_script(sess(), rows, 64, &part) * 8 - 1;
    TEST_ASSERT_TRUE(part > 0 && h > part + 23);
    render_at("read_claude_end", now + APP_READ_HOLD_START_MS + (uint32_t)(h - 23 - part) * 125 + 1000);
    // the next lap: your prompt on top, then the rule and Claude's first row coming up
    uint32_t lap = APP_READ_HOLD_START_MS + (uint32_t)(h - 23) * 125 + APP_READ_HOLD_START_MS + APP_READ_HOLD_END_MS;
    uint32_t skip = APP_READ_HOLD_START_MS + (uint32_t)part * 125;  // it started on Claude's part
    render_at("read_exchange_you_then_claude", now + lap - skip + 1000);
    render_at("read_exchange_rule", now + lap - skip + APP_READ_HOLD_START_MS + 125 * 24);  // BRANCH · rule · MERGING
  }
  // your next prompt ("yes"): Claude's last reply stays below it
  now += 60000;
  say("UserPromptSubmit", "\"prompt\":\"yes\"");
  render_at("read_yes_keeps_the_reply", now + 1000);
  // a second session and a waiting prompt: the header blinks "1!" and says 1/2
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
  TEST_ASSERT_EQUAL_STRING("hello there", cJSON_GetObjectItem(s0, "you")->valuestring);
  TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(s0, "said")->valuestring);
  TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(s0, "said_by")->valuestring);
  TEST_ASSERT_EQUAL_INT(-1, cJSON_GetObjectItem(s0, "said_s")->valueint);
  cJSON_Delete(r);
  free(js);
  say("Stop", "\"last_assistant_message\":\"hi!\"");
  js = api_state_json(&app);
  r = cJSON_Parse(js);
  s0 = cJSON_GetArrayItem(cJSON_GetObjectItem(r, "sessions"), 0);
  TEST_ASSERT_EQUAL_STRING("hello there", cJSON_GetObjectItem(s0, "you")->valuestring);
  TEST_ASSERT_EQUAL_STRING("hi!", cJSON_GetObjectItem(s0, "said")->valuestring);
  TEST_ASSERT_EQUAL_STRING("claude", cJSON_GetObjectItem(s0, "said_by")->valuestring);
  cJSON_Delete(r);
  free(js);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_clean_maps_typography_and_strips_markdown);
  RUN_TEST(test_clean_is_bounded_and_never_splits_a_character);
  RUN_TEST(test_key_is_the_same_whichever_way_the_text_came);
  RUN_TEST(test_prompt_and_claudes_words_are_both_kept);
  RUN_TEST(test_a_long_final_message_survives_trimming);
  RUN_TEST(test_triangle_opens_read_circle_leaves_and_prompts_come_back_to_it);
  RUN_TEST(test_ps_menu_open_big_goes_straight_to_read);
  RUN_TEST(test_scroll_holds_then_creeps_up_one_px_and_loops);
  RUN_TEST(test_scroll_stops_on_claudes_first_row_and_can_start_there);
  RUN_TEST(test_script_is_your_prompt_a_rule_then_claudes_words);
  RUN_TEST(test_wrap_breaks_at_spaces_or_hyphens_and_cuts_only_words_too_long);
  RUN_TEST(test_title_is_the_spinner_word_never_the_name);
  RUN_TEST(test_goldens);
  RUN_TEST(test_state_json_has_the_words_and_the_mode);
  return UNITY_END();
}
