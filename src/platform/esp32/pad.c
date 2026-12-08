// Controllers via Bluepad32 custom platform (DualSense, DualShock 4, Switch Pro, Joy-Con, ...). Callbacks run on
// the BTstack run-loop thread. Buttons are reported BY POSITION (Bluepad32 already puts Nintendo's B/A/Y/X in the
// bottom/right/left/top spots); the core maps positions to roles per controller kind (core/padmap.h).
#include "pad.h"

#include <btstack_run_loop.h>
#include <esp_coexist.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <nvs.h>
#include <stdio.h>
#include <string.h>
#include <uni.h>

#include "core/padmap.h"
#include "shell.h"

static const char* TAG = "pad";

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static pad_info_t s_info;          // published snapshot (guarded by s_mux)
static uni_hid_device_t* s_dev;    // BT thread only: PLAYER 1 (drives everything)
static uint32_t s_prev_buttons;    // BT thread only
// PLAYER 2: a second controller. Its presses go to the shell marked player 2 (two-player games only). When player 1
// leaves, player 2 is promoted (the Tidbyt is never left without its main controller).
static pad_info_t s_info2;         // published snapshot (guarded by s_mux)
static uni_hid_device_t* s_dev2;   // BT thread only
static uint32_t s_prev2, s_stick_prev2;  // BT thread only
static int64_t s_last_report_us, s_window_start_us;
static uint32_t s_window_reports, s_window_gap;

// feedback requested from other tasks, applied on the BT thread
static uint8_t s_r = 0x14, s_g = 0x40, s_b = 0xff;  // idle blue until the app says otherwise
static uint16_t s_rumble_ms;
static uint8_t s_r2 = 0x3c, s_g2 = 0x8c, s_b2 = 0xff;  // player 2: blue
static uint16_t s_rumble2_ms;
static volatile bool s_fb2_scheduled;
static btstack_context_callback_registration_t s_fb2_reg;
static volatile bool s_fb_scheduled;
static volatile bool s_bt_ready;  // BTstack run loop exists (set in on_init, called from uni_init)
static btstack_context_callback_registration_t s_fb_reg;

// Bluepad32's controller type → our kind (labels, mapping and the per-kind face layout setting).
static pad_kind_t kind_of(const uni_hid_device_t* d) {
  switch (d->controller_type) {
    case CONTROLLER_TYPE_PS5Controller: return PAD_KIND_DUALSENSE;
    case CONTROLLER_TYPE_PS4Controller: return PAD_KIND_DUALSHOCK4;
    case CONTROLLER_TYPE_SwitchProController: return PAD_KIND_SWITCH_PRO;  // also the Switch Online SNES pad
    case CONTROLLER_TYPE_SwitchJoyConLeft:
    case CONTROLLER_TYPE_SwitchJoyConRight: return PAD_KIND_JOYCON;
    default: return PAD_KIND_OTHER;
  }
}

static uint32_t s_stick_prev;  // BT thread only: the d-pad bits the left stick produced last report

static uint32_t to_core(const uni_gamepad_t* gp, uint32_t* stick_prev) {
  uint32_t b = 0;
  uint32_t stick = padmap_stick_dirs(gp->axis_x, gp->axis_y, *stick_prev);  // the stick navigates too
  if (stick != *stick_prev && stick) ESP_LOGD(TAG, "stick → %s", stick == BTN_UP ? "up" : stick == BTN_DOWN ? "down" : stick == BTN_LEFT ? "left" : "right");
  *stick_prev = stick;
  b |= stick;
  if (gp->dpad & DPAD_UP) b |= BTN_UP;
  if (gp->dpad & DPAD_DOWN) b |= BTN_DOWN;
  if (gp->dpad & DPAD_LEFT) b |= BTN_LEFT;
  if (gp->dpad & DPAD_RIGHT) b |= BTN_RIGHT;
  if (gp->buttons & BUTTON_A) b |= BTN_CROSS;
  if (gp->buttons & BUTTON_B) b |= BTN_CIRCLE;
  if (gp->buttons & BUTTON_X) b |= BTN_SQUARE;
  if (gp->buttons & BUTTON_Y) b |= BTN_TRIANGLE;
  if (gp->buttons & BUTTON_SHOULDER_L) b |= BTN_L1;
  if (gp->buttons & BUTTON_SHOULDER_R) b |= BTN_R1;
  if (gp->buttons & BUTTON_TRIGGER_L) b |= BTN_L2;
  if (gp->buttons & BUTTON_TRIGGER_R) b |= BTN_R2;
  if (gp->buttons & BUTTON_THUMB_L) b |= BTN_L3;
  if (gp->buttons & BUTTON_THUMB_R) b |= BTN_R3;
  if (gp->misc_buttons & MISC_BUTTON_SELECT) b |= BTN_CREATE;
  if (gp->misc_buttons & MISC_BUTTON_START) b |= BTN_OPTIONS;
  if (gp->misc_buttons & MISC_BUTTON_SYSTEM) b |= BTN_PS;
  if (gp->misc_buttons & MISC_BUTTON_CAPTURE) b |= BTN_MUTE;
  return b;
}

static void apply_feedback(void* ctx) {
  (void)ctx;
  s_fb_scheduled = false;
  taskENTER_CRITICAL(&s_mux);
  uint8_t r = s_r, g = s_g, b = s_b;
  uint16_t ms = s_rumble_ms;
  s_rumble_ms = 0;
  taskEXIT_CRITICAL(&s_mux);
  if (!s_dev) return;
  static uint8_t s_leds = 0xff;  // last player-LED pattern sent (Switch: each change is a subcommand)
  if (s_dev->report_parser.set_lightbar_color) {
    s_dev->report_parser.set_lightbar_color(s_dev, r, g, b);
  } else if (s_dev->report_parser.set_player_leds) {  // no lightbar (Switch): the colour as player LEDs
    uint8_t leds = padmap_player_leds(((uint32_t)r << 16) | ((uint32_t)g << 8) | b);
    if (leds != s_leds) {
      s_dev->report_parser.set_player_leds(s_dev, leds);
      ESP_LOGI(TAG, "no lightbar: player LEDs 0x%x for #%02x%02x%02x", leds, r, g, b);
      s_leds = leds;
    }
  }
  if (ms && s_dev->report_parser.play_dual_rumble) s_dev->report_parser.play_dual_rumble(s_dev, 0, ms, 160, 60);
  else if (ms) ESP_LOGD(TAG, "'%s' has no rumble; skipped %ums", s_dev->name, ms);
  ESP_LOGD(TAG, "feedback applied #%02x%02x%02x rumble %ums", r, g, b, ms);
}

void pad_feedback(uint8_t r, uint8_t g, uint8_t b, uint16_t rumble_ms) {
  taskENTER_CRITICAL(&s_mux);
  s_r = r;
  s_g = g;
  s_b = b;
  if (rumble_ms) s_rumble_ms = rumble_ms;
  taskEXIT_CRITICAL(&s_mux);
  // Before Bluetooth is up there is no run loop to post to (that asserted at boot); the colour is
  // remembered and applied when a controller becomes ready.
  if (s_bt_ready && !s_fb_scheduled) {  // one registration in flight at a time (BTstack links it into a list)
    s_fb_scheduled = true;
    s_fb_reg.callback = apply_feedback;
    btstack_run_loop_execute_on_main_thread(&s_fb_reg);
  }
  ESP_LOGI(TAG, "lightbar #%02x%02x%02x%s", r, g, b, rumble_ms ? " + rumble" : "");
}

static void apply_feedback2(void* ctx) {  // BT thread: player 2's lightbar + rumble
  (void)ctx;
  s_fb2_scheduled = false;
  taskENTER_CRITICAL(&s_mux);
  uint8_t r = s_r2, g = s_g2, b = s_b2;
  uint16_t ms = s_rumble2_ms;
  s_rumble2_ms = 0;
  taskEXIT_CRITICAL(&s_mux);
  if (!s_dev2) return;
  if (s_dev2->report_parser.set_lightbar_color) s_dev2->report_parser.set_lightbar_color(s_dev2, r, g, b);
  if (ms && s_dev2->report_parser.play_dual_rumble) s_dev2->report_parser.play_dual_rumble(s_dev2, 0, ms, 160, 60);
}

void pad_feedback2(uint8_t r, uint8_t g, uint8_t b, uint16_t rumble_ms) {
  taskENTER_CRITICAL(&s_mux);
  s_r2 = r;
  s_g2 = g;
  s_b2 = b;
  if (rumble_ms) s_rumble2_ms = rumble_ms;
  taskEXIT_CRITICAL(&s_mux);
  if (s_bt_ready && !s_fb2_scheduled) {
    s_fb2_scheduled = true;
    s_fb2_reg.callback = apply_feedback2;
    btstack_run_loop_execute_on_main_thread(&s_fb2_reg);
  }
  ESP_LOGD(TAG, "player 2 lightbar #%02x%02x%02x%s", r, g, b, rumble_ms ? " + rumble" : "");
}

void pad_info2(pad_info_t* out) {
  taskENTER_CRITICAL(&s_mux);
  *out = s_info2;
  taskEXIT_CRITICAL(&s_mux);
}

void pad_info(pad_info_t* out) {
  taskENTER_CRITICAL(&s_mux);
  *out = s_info;
  taskEXIT_CRITICAL(&s_mux);
}

// ---------------------------------------------------------------- Bluepad32 platform callbacks

static void on_init(int argc, const char** argv) {
  (void)argc;
  (void)argv;
  s_bt_ready = true;
  ESP_LOGI(TAG, "platform init");
}

static int s_paired_cache = -1;  // -1 unknown

bool pad_paired_once(void) {
  if (s_paired_cache >= 0) return s_paired_cache;
  nvs_handle_t h;
  uint8_t v = 0;
  if (nvs_open("ctpad", NVS_READONLY, &h) == ESP_OK) {
    nvs_get_u8(h, "paired", &v);
    nvs_close(h);
  }
  s_paired_cache = v ? 1 : 0;
  return v;
}

static bool paired_once(void) {
  nvs_handle_t h;
  uint8_t v = 0;
  if (nvs_open("ctpad", NVS_READONLY, &h) == ESP_OK) {
    nvs_get_u8(h, "paired", &v);
    nvs_close(h);
  }
  return v;
}

// The last controller kind is remembered (NVS "ctpad"/"kind") so button labels (✕/○ vs A/B) match the controller
// you use even before it reconnects after a restart.
static void save_last_kind(uint8_t kind) {
  nvs_handle_t h;
  uint8_t v = 0xff;
  esp_err_t err = nvs_open("ctpad", NVS_READWRITE, &h);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "last kind: nvs_open failed: %s", esp_err_to_name(err));
    return;
  }
  if (nvs_get_u8(h, "kind", &v) != ESP_OK || v != kind) {
    err = nvs_set_u8(h, "kind", kind);
    if (err == ESP_OK) err = nvs_commit(h);
    if (err == ESP_OK) ESP_LOGI(TAG, "last controller kind saved: %s", padmap_kind_id((pad_kind_t)kind));
    else ESP_LOGE(TAG, "last controller kind save failed: %s", esp_err_to_name(err));
  }
  nvs_close(h);
}

static uint8_t load_last_kind(void) {
  nvs_handle_t h;
  uint8_t v = PAD_KIND_DUALSENSE;
  if (nvs_open("ctpad", NVS_READONLY, &h) == ESP_OK) {
    if (nvs_get_u8(h, "kind", &v) != ESP_OK || v >= PAD_KIND_COUNT) v = PAD_KIND_DUALSENSE;
    nvs_close(h);
  }
  ESP_LOGI(TAG, "last controller kind at boot: %s (button labels until one connects)", padmap_kind_id((pad_kind_t)v));
  return v;
}

static void mark_paired(void) {
  s_paired_cache = 1;
  nvs_handle_t h;
  if (nvs_open("ctpad", NVS_READWRITE, &h) != ESP_OK) return;
  uint8_t v = 0;
  if (nvs_get_u8(h, "paired", &v) != ESP_OK || !v) {
    nvs_set_u8(h, "paired", 1);
    nvs_commit(h);
    ESP_LOGI(TAG, "first controller paired (after this, searching only in the power-on window or PAIR CONTROLLER)");
  }
  nvs_close(h);
}

// Requests from other tasks are posted to the BT thread with btstack_run_loop_execute_on_main_thread. A
// registration is linked into BTstack's list until it runs, so each one is posted at most once at a time (posting
// it again while queued corrupts the list), and never before the run loop exists (that asserts): a request made
// before Bluetooth is up is applied in on_init_complete.
static volatile bool s_paused;
static volatile bool s_pause_queued, s_forget_queued, s_forget_wanted;
static btstack_context_callback_registration_t s_pause_reg;

static void apply_pause(void* arg) {  // BT thread
  (void)arg;
  s_pause_queued = false;
  if (s_paused) {
    uni_bt_allow_incoming_connections(false);  // also stops searching
    if (s_dev) {
      ESP_LOGI(TAG, "pause: disconnecting '%s' (CONTROLLER OFF chosen for WiFi setup)", s_dev->name);
      uni_hid_device_disconnect(s_dev);
    }
    if (s_dev2) uni_hid_device_disconnect(s_dev2);
  } else {
    uni_bt_allow_incoming_connections(true);
  }
  ESP_LOGI(TAG, "bluetooth %s", s_paused ? "PAUSED for WiFi setup (controller off, chosen on the setup screen)" : "back: press PS to reconnect the controller");
}

void pad_pause(bool paused) {
  if (paused == s_paused) return;
  s_paused = paused;  // apply_pause reads the latest value when it runs
  if (!s_bt_ready) {
    ESP_LOGI(TAG, "pause=%d requested before bluetooth is up: applied when it is", (int)paused);
    return;
  }
  if (s_pause_queued) return;
  s_pause_queued = true;
  s_pause_reg.callback = apply_pause;
  btstack_run_loop_execute_on_main_thread(&s_pause_reg);
}

// ---- quiet mode (WiFi setup): keep the controller, shrink its airtime -------------------------------------------
// The setup network (SoftAP) has to beacon every ~100 ms and answer phones; a DualSense streams 200-450 reports/s
// in active mode, which is what starved it (2026-12-06: phones couldn't find the network). Instead of dropping the
// controller we (1) stop searching, (2) put its link in Bluetooth sniff mode: it may only talk at one anchor every
// 15-20 ms (about 50 reports/s, plenty for menus), and (3) ask the coexistence scheduler to prefer WiFi. Paired
// controllers may still reconnect (page scan costs <1% airtime); a controller that connects while quiet goes
// straight into sniff. pad_pause() (controller off) stays as the user's fallback.
#define SNIFF_MIN_SLOTS 24  // 15 ms (units of 0.625 ms)
#define SNIFF_MAX_SLOTS 32  // 20 ms
#define SNIFF_ATTEMPT 4     // 2.5 ms listen window per anchor
#define SNIFF_TIMEOUT 2
static volatile bool s_quiet, s_quiet_queued;
static btstack_context_callback_registration_t s_quiet_reg;
static btstack_packet_callback_registration_t s_hci_reg;

static void sniff_apply(uni_hid_device_t* d, bool on) {  // BT thread
  hci_con_handle_t h = d->conn.handle;
  uint8_t st = on ? gap_sniff_mode_enter(h, SNIFF_MIN_SLOTS, SNIFF_MAX_SLOTS, SNIFF_ATTEMPT, SNIFF_TIMEOUT)
                  : gap_sniff_mode_exit(h);
  if (st)
    ESP_LOGW(TAG, "sniff %s request for '%s' (link 0x%04x) refused locally: status 0x%02x", on ? "enter" : "exit",
             d->name, (unsigned)h, (unsigned)st);
  else
    ESP_LOGI(TAG, "sniff %s requested for '%s' (%s)", on ? "enter" : "exit", d->name,
             on ? "15-20 ms anchors: WiFi setup gets the airtime" : "back to full rate");
}

static void coex_prefer(bool wifi) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  esp_err_t e = esp_coex_preference_set(wifi ? ESP_COEX_PREFER_WIFI : ESP_COEX_PREFER_BALANCE);
#pragma GCC diagnostic pop
  if (e != ESP_OK) ESP_LOGW(TAG, "coex preference %s: %s", wifi ? "WIFI" : "BALANCE", esp_err_to_name(e));
  else ESP_LOGI(TAG, "coex preference %s", wifi ? "WIFI (setup network)" : "BALANCE");
}

static void apply_quiet(void* arg) {  // BT thread
  (void)arg;
  s_quiet_queued = false;
  bool q = s_quiet;
  coex_prefer(q);
  if (q) uni_bt_stop_scanning_unsafe();  // the search (inquiry) is the heaviest thing BT does
  if (s_dev) sniff_apply(s_dev, q);
  if (s_dev2) sniff_apply(s_dev2, q);
  ESP_LOGI(TAG, "bluetooth %s", q ? "QUIET for WiFi setup: controller stays connected (sniff), no searching"
                                 : "back to normal (controller at full rate)");
}

void pad_quiet(bool on) {
  if (on == s_quiet) return;
  s_quiet = on;  // apply_quiet reads the latest value when it runs
  if (!s_bt_ready) {
    ESP_LOGI(TAG, "quiet=%d requested before bluetooth is up: applied when it is", (int)on);
    return;
  }
  if (s_quiet_queued) return;
  s_quiet_queued = true;
  s_quiet_reg.callback = apply_quiet;
  btstack_run_loop_execute_on_main_thread(&s_quiet_reg);
}

// Every link mode change, so a hand test can see whether the controller accepted sniff (mode 2) and at what interval.
static void on_hci(uint8_t type, uint16_t ch, uint8_t* packet, uint16_t size) {
  (void)ch;
  (void)size;
  if (type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_MODE_CHANGE) return;
  uint8_t st = hci_event_mode_change_get_status(packet), mode = hci_event_mode_change_get_mode(packet);
  uint16_t iv = hci_event_mode_change_get_interval(packet);
  hci_con_handle_t h = hci_event_mode_change_get_handle(packet);
  const char* m = mode == 0 ? "ACTIVE" : mode == 1 ? "HOLD" : mode == 2 ? "SNIFF" : "?";
  if (st)
    ESP_LOGW(TAG, "link 0x%04x mode change FAILED (status 0x%02x): the controller refused; stays %s", (unsigned)h,
             (unsigned)st, m);
  else
    ESP_LOGI(TAG, "link 0x%04x now %s%s (interval %u slots = %u.%u ms)", (unsigned)h, m,
             mode == 2 && !s_quiet ? ", the controller's own choice" : "", (unsigned)iv, (unsigned)(iv * 625 / 1000),
             (unsigned)(iv * 625 % 1000 / 100));
}

static btstack_context_callback_registration_t s_forget_reg;

static void apply_forget(void* arg) {  // BT thread
  (void)arg;
  s_forget_queued = false;
  s_forget_wanted = false;
  if (s_dev) uni_hid_device_disconnect(s_dev);
  if (s_dev2) uni_hid_device_disconnect(s_dev2);
  uni_bt_del_keys_unsafe();
  nvs_handle_t h;
  if (nvs_open("ctpad", NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_key(h, "paired");
    s_paired_cache = 0;
    nvs_commit(h);
    nvs_close(h);
  }
  uni_bt_start_scanning_and_autoconnect_unsafe();  // nothing paired now: always listening for a new one
  ESP_LOGI(TAG, "forgot ALL controller pairings; searching (DualSense: hold PS + Create)");
}

void pad_forget_all(void) {
  s_forget_wanted = true;
  if (!s_bt_ready) {
    ESP_LOGI(TAG, "forget-all requested before bluetooth is up: applied when it is");
    return;
  }
  if (s_forget_queued) {
    ESP_LOGI(TAG, "forget-all already queued");
    return;
  }
  s_forget_queued = true;
  s_forget_reg.callback = apply_forget;
  btstack_run_loop_execute_on_main_thread(&s_forget_reg);
}

// Face layout per controller kind (CONTROLLER SETTINGS), in NVS "ctpad" as lay_<kind id> = 0 bottom / 1 right.
int pad_layout_load(int kind) {
  char key[16];
  snprintf(key, sizeof(key), "lay_%s", padmap_kind_id((pad_kind_t)kind));
  nvs_handle_t h;
  uint8_t v = 0xff;
  if (nvs_open("ctpad", NVS_READONLY, &h) == ESP_OK) {
    nvs_get_u8(h, key, &v);
    nvs_close(h);
  }
  return v <= 1 ? v : -1;
}

void pad_layout_save(int kind, int layout) {
  char key[16];
  snprintf(key, sizeof(key), "lay_%s", padmap_kind_id((pad_kind_t)kind));
  nvs_handle_t h;
  esp_err_t err = nvs_open("ctpad", NVS_READWRITE, &h);
  if (err == ESP_OK) {
    err = nvs_set_u8(h, key, (uint8_t)layout);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
  }
  if (err == ESP_OK) ESP_LOGI(TAG, "saved %s = %d", key, layout);
  else ESP_LOGE(TAG, "saving %s failed: %s", key, esp_err_to_name(err));
}

static volatile int s_search_early = -1;  // pad_set_search before bluetooth was up: -1 none, else the wish

void pad_set_search(bool on) {
  if (!s_bt_ready) {  // no run loop to post to yet: on_init_complete applies it
    s_search_early = on;
    ESP_LOGI(TAG, "controller search %s requested before bluetooth is up: applied when it is", on ? "ON" : "off");
    return;
  }
  if (on) {  // a fresh search: forget what the last one saw (the page shows "found" per search)
    taskENTER_CRITICAL(&s_mux);
    s_info.found[0] = 0;
    taskEXIT_CRITICAL(&s_mux);
  }
  if (on) uni_bt_start_scanning_and_autoconnect_safe();
  else uni_bt_stop_scanning_safe();
  ESP_LOGI(TAG, "controller search %s", on ? "ON" : "off (paired controllers reconnect with PS)");
}

static void on_init_complete(void) {
  ESP_LOGI(TAG, "bluetooth ready; stored pairings:");
  uni_bt_list_keys_unsafe();
  uni_bt_allow_incoming_connections(true);  // paired controllers reconnect (they page us) without any searching
  // Power-on = pairing window (the shell stops the search when it ends, unless nothing has ever paired).
  uni_bt_start_scanning_and_autoconnect_unsafe();
  ESP_LOGI(TAG, "searching (power-on window%s) — DualSense: hold PS + Create; Switch: hold sync",
           paired_once() ? "" : "; never paired: keeps searching");
  // Switch 2 controllers (BLE, new protocol) have no parser in the vendored Bluepad32 4.2.0: they won't pair.
  if (s_search_early == 0) {
    uni_bt_stop_scanning_unsafe();
    ESP_LOGI(TAG, "controller search off (asked for before bluetooth was up)");
  }
  if (s_forget_wanted) apply_forget(NULL);  // asked for before Bluetooth was up
  s_hci_reg.callback = on_hci;
  hci_add_event_handler(&s_hci_reg);
  if (s_quiet) apply_quiet(NULL);
  if (s_paused) apply_pause(NULL);
}

static uni_error_t on_discovered(bd_addr_t addr, const char* name, uint16_t cod, uint8_t rssi) {
  ESP_LOGI(TAG, "discovered %s '%s' cod=0x%04x rssi=%d", bd_addr_to_str(addr), name ? name : "", cod, rssi);
  if (((cod & UNI_BT_COD_MINOR_MASK) & UNI_BT_COD_MINOR_KEYBOARD) == UNI_BT_COD_MINOR_KEYBOARD) {
    ESP_LOGI(TAG, "ignoring keyboard");
    return UNI_ERROR_IGNORE_DEVICE;
  }
  if (name && name[0]) {  // for the page's pairing status ("found Joy-Con (R)" before it connects)
    taskENTER_CRITICAL(&s_mux);
    strlcpy(s_info.found, name, sizeof(s_info.found));
    taskEXIT_CRITICAL(&s_mux);
  }
  return UNI_ERROR_SUCCESS;
}

static void on_connected(uni_hid_device_t* d) { ESP_LOGI(TAG, "connected %s", bd_addr_to_str(d->conn.btaddr)); }

static void clear_info(pad_info_t* in, bool keep_kind) {  // caller holds s_mux
  uint8_t kind = in->state.kind;
  memset(&in->state, 0, sizeof(in->state));
  in->state.battery = PAD_BATTERY_UNKNOWN;
  if (keep_kind) in->state.kind = kind;
  in->name[0] = 0;
}

static void on_disconnected(uni_hid_device_t* d) {
  ESP_LOGW(TAG, "disconnected '%s'%s", d->name, d == s_dev2 ? " (player 2)" : "");
  if (d == s_dev2) {
    s_dev2 = NULL;
    s_prev2 = s_stick_prev2 = 0;
    taskENTER_CRITICAL(&s_mux);
    clear_info(&s_info2, false);
    taskEXIT_CRITICAL(&s_mux);
    return;
  }
  if (d == s_dev && s_dev2) {  // player 1 left: player 2 becomes player 1 (never without a main controller)
    s_dev = s_dev2;
    s_dev2 = NULL;
    s_prev_buttons = s_prev2;
    s_stick_prev = s_stick_prev2;
    s_prev2 = s_stick_prev2 = 0;
    taskENTER_CRITICAL(&s_mux);
    s_info.state = s_info2.state;
    memcpy(s_info.name, s_info2.name, sizeof(s_info.name));
    clear_info(&s_info2, false);
    taskEXIT_CRITICAL(&s_mux);
    ESP_LOGW(TAG, "player 1 left: '%s' (was player 2) is player 1 now", s_dev->name);
    if (s_dev->report_parser.set_player_leds) s_dev->report_parser.set_player_leds(s_dev, 0x01);
    apply_feedback(NULL);  // player 1's colour
    return;
  }
  if (d == s_dev) s_dev = NULL;
  s_prev_buttons = 0;
  taskENTER_CRITICAL(&s_mux);
  uint8_t kind = s_info.state.kind;  // keep the last kind: labels stay "HOME = MENU" while a Switch pad sleeps
  memset(&s_info.state, 0, sizeof(s_info.state));
  s_info.state.battery = PAD_BATTERY_UNKNOWN;
  s_info.state.kind = kind;
  taskEXIT_CRITICAL(&s_mux);
}

static uni_error_t on_ready(uni_hid_device_t* d) {
  if (s_dev && s_dev != d) {
    if (s_dev2 && s_dev2 != d) {
      ESP_LOGW(TAG, "third controller '%s' ignored (two at most)", d->name);
      return UNI_ERROR_IGNORE_DEVICE;
    }
    s_dev2 = d;  // PLAYER 2
    s_prev2 = s_stick_prev2 = 0;
    pad_kind_t kind2 = kind_of(d);
    ESP_LOGI(TAG, "READY player 2 '%s' (%s): two-player games only", d->name, padmap_kind_id(kind2));
    mark_paired();
    taskENTER_CRITICAL(&s_mux);
    s_info2.state.connected = true;
    s_info2.state.kind = (uint8_t)kind2;
    s_info2.state.battery = PAD_BATTERY_UNKNOWN;
    strncpy(s_info2.name, d->name, sizeof(s_info2.name) - 1);
    s_rumble2_ms = 150;  // hello rumble
    taskEXIT_CRITICAL(&s_mux);
    if (d->report_parser.set_player_leds) d->report_parser.set_player_leds(d, 0x03);  // two LEDs: player 2
    apply_feedback2(NULL);
    if (s_quiet) sniff_apply(d, true);
    return UNI_ERROR_SUCCESS;
  }
  s_dev = d;
  s_prev_buttons = 0;
  pad_kind_t kind = kind_of(d);
  ESP_LOGI(TAG, "READY '%s' type=0x%02x (%s) vid=0x%04x pid=0x%04x lightbar=%s rumble=%s player_leds=%s", d->name,
           (unsigned)d->controller_type, padmap_kind_id(kind), uni_hid_device_get_vendor_id(d),
           uni_hid_device_get_product_id(d), d->report_parser.set_lightbar_color ? "yes" : "no",
           d->report_parser.play_dual_rumble ? "yes" : "no", d->report_parser.set_player_leds ? "yes" : "no");
  mark_paired();
  save_last_kind((uint8_t)kind);
  taskENTER_CRITICAL(&s_mux);
  s_info.state.connected = true;
  s_info.state.kind = (uint8_t)kind;
  strncpy(s_info.name, d->name, sizeof(s_info.name) - 1);
  s_rumble_ms = 150;  // hello rumble
  taskEXIT_CRITICAL(&s_mux);
  if (d->report_parser.set_player_leds) d->report_parser.set_player_leds(d, 0x01);
  apply_feedback(NULL);  // restore the app's current lightbar colour
  if (s_quiet) sniff_apply(d, true);  // connected during WiFi setup: straight to low airtime
  return UNI_ERROR_SUCCESS;
}

static void on_controller_data2(uni_hid_device_t* d, uni_controller_t* ctl) {  // player 2's reports
  const uni_gamepad_t* gp = &ctl->gamepad;
  uint32_t buttons = to_core(gp, &s_stick_prev2);
  uint32_t down = buttons & ~s_prev2;
  s_prev2 = buttons;
  taskENTER_CRITICAL(&s_mux);
  pad_state_t* p = &s_info2.state;
  p->connected = true;
  p->buttons = buttons;
  p->lx = (int16_t)gp->axis_x;
  p->ly = (int16_t)gp->axis_y;
  p->rx = (int16_t)gp->axis_rx;
  p->ry = (int16_t)gp->axis_ry;
  p->l2 = (uint16_t)gp->brake;
  p->r2 = (uint16_t)gp->throttle;
  p->battery = ctl->battery;
  uint8_t kind = p->kind;
  taskEXIT_CRITICAL(&s_mux);
  for (uint32_t bit = 1; down; bit <<= 1) {
    if (!(down & bit)) continue;
    down &= ~bit;
    s_info2.presses++;
    ESP_LOGI(TAG, "player 2 press 0x%05x (held 0x%05x) '%s'", (unsigned)bit, (unsigned)buttons, d->name);
    shell_post_press2(bit, buttons, kind);
  }
}

static void on_controller_data(uni_hid_device_t* d, uni_controller_t* ctl) {
  if (ctl->klass != UNI_CONTROLLER_CLASS_GAMEPAD) return;
  if (d == s_dev2) {
    on_controller_data2(d, ctl);
    return;
  }
  if (d != s_dev) return;
  const uni_gamepad_t* gp = &ctl->gamepad;
  int64_t now = esp_timer_get_time();
  if (s_last_report_us) {
    uint32_t gap = (uint32_t)((now - s_last_report_us) / 1000);
    if (gap > s_window_gap) s_window_gap = gap;
  }
  s_last_report_us = now;
  s_window_reports++;

  uint32_t buttons = to_core(gp, &s_stick_prev);
  uint32_t down = buttons & ~s_prev_buttons;
  s_prev_buttons = buttons;

  taskENTER_CRITICAL(&s_mux);
  pad_state_t* p = &s_info.state;
  p->connected = true;
  p->buttons = buttons;
  p->lx = (int16_t)gp->axis_x;
  p->ly = (int16_t)gp->axis_y;
  p->rx = (int16_t)gp->axis_rx;
  p->ry = (int16_t)gp->axis_ry;
  p->l2 = (uint16_t)gp->brake;
  p->r2 = (uint16_t)gp->throttle;
  p->battery = ctl->battery;
  if (now - s_window_start_us >= 1000000) {
    s_info.report_hz = s_window_reports;
    s_info.max_gap_ms = s_window_gap;
    s_window_reports = 0;
    s_window_gap = 0;
    s_window_start_us = now;
  }
  taskEXIT_CRITICAL(&s_mux);

  for (uint32_t bit = 1; down; bit <<= 1) {
    if (!(down & bit)) continue;
    down &= ~bit;
    s_info.presses++;
    ESP_LOGI(TAG, "press 0x%05x (held 0x%05x)", (unsigned)bit, (unsigned)buttons);
    shell_post_press(bit, buttons, s_info.state.kind);
  }
}

static const uni_property_t* get_property(uni_property_idx_t idx) {
  (void)idx;
  return NULL;
}

static void on_oob_event(uni_platform_oob_event_t event, void* data) {
  // The PS button arrives as a system OOB event *and* in misc_buttons; we use misc_buttons.
  if (event == UNI_PLATFORM_OOB_BLUETOOTH_ENABLED) ESP_LOGI(TAG, "bluetooth scanning=%d", (int)(bool)data);
}

struct uni_platform* pad_get_platform(void) {
  static struct uni_platform plat = {
      .name = "claude-tidbyt",
      .init = on_init,
      .on_init_complete = on_init_complete,
      .on_device_discovered = on_discovered,
      .on_device_connected = on_connected,
      .on_device_disconnected = on_disconnected,
      .on_device_ready = on_ready,
      .on_oob_event = on_oob_event,
      .on_controller_data = on_controller_data,
      .get_property = get_property,
  };
  s_info.state.battery = PAD_BATTERY_UNKNOWN;
  s_info.state.kind = load_last_kind();  // NVS is up (main inits it before Bluetooth)
  return &plat;
}
