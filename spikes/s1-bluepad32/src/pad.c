// Spike S1 — DualSense via Bluepad32. Runs on the BTstack run-loop thread.
// Logs every lifecycle step; button edges drive lightbar/rumble so we can feel round-trips.
#include "pad.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <string.h>
#include <uni.h>

#include "metrics.h"

static const char* TAG = "pad";
static pad_snapshot_t s_pad;  // only touched on the BT thread; published via pad_snapshot_update()

static void lightbar(uni_hid_device_t* d, uint8_t r, uint8_t g, uint8_t b) {
  if (d->report_parser.set_lightbar_color) d->report_parser.set_lightbar_color(d, r, g, b);
}
static void rumble(uni_hid_device_t* d, uint16_t ms, uint8_t weak, uint8_t strong) {
  if (d->report_parser.play_dual_rumble) d->report_parser.play_dual_rumble(d, 0, ms, weak, strong);
}

static void pad_init(int argc, const char** argv) {
  (void)argc;
  (void)argv;
  ESP_LOGI(TAG, "platform init");
}

static void pad_on_init_complete(void) {
  ESP_LOGI(TAG, "bluetooth ready: listing stored pairings (kept, not deleted)");
  uni_bt_list_keys_unsafe();
  uni_bt_start_scanning_and_autoconnect_unsafe();
  uni_bt_allow_incoming_connections(true);
  ESP_LOGI(TAG, "scanning — hold PS + Create on the DualSense until the lightbar blinks");
}

static uni_error_t pad_on_device_discovered(bd_addr_t addr, const char* name, uint16_t cod, uint8_t rssi) {
  ESP_LOGI(TAG, "discovered %s name='%s' cod=0x%04x rssi=%d", bd_addr_to_str(addr), name ? name : "", cod, rssi);
  if (((cod & UNI_BT_COD_MINOR_MASK) & UNI_BT_COD_MINOR_KEYBOARD) == UNI_BT_COD_MINOR_KEYBOARD) {
    ESP_LOGI(TAG, "ignoring keyboard");
    return UNI_ERROR_IGNORE_DEVICE;
  }
  return UNI_ERROR_SUCCESS;
}

static void pad_on_device_connected(uni_hid_device_t* d) {
  ESP_LOGI(TAG, "connected %s", bd_addr_to_str(d->conn.btaddr));
}

static void pad_on_device_disconnected(uni_hid_device_t* d) {
  ESP_LOGW(TAG, "disconnected '%s'", d->name);
  s_pad.connected = false;
  pad_snapshot_update(&s_pad);
}

static uni_error_t pad_on_device_ready(uni_hid_device_t* d) {
  ESP_LOGI(TAG, "READY '%s' (hello rumble + amber lightbar)", d->name);
  memset(&s_pad, 0, sizeof(s_pad));
  s_pad.connected = true;
  strncpy(s_pad.name, d->name, sizeof(s_pad.name) - 1);
  pad_snapshot_update(&s_pad);
  if (d->report_parser.set_player_leds) d->report_parser.set_player_leds(d, 0x01);
  lightbar(d, 0xff, 0x8a, 0x3d);  // Claude orange
  rumble(d, 150, 128, 40);
  return UNI_ERROR_SUCCESS;
}

static void on_edge(uni_hid_device_t* d, const uni_gamepad_t* gp, uint16_t down, uint8_t misc_down, uint8_t dpad_down) {
  ESP_LOGI(TAG, "press buttons=0x%04x misc=0x%02x dpad=0x%02x", down, misc_down, dpad_down);
  (void)gp;
  if (down & BUTTON_A) { lightbar(d, 0x20, 0x60, 0xff); rumble(d, 60, 200, 0); }  // ✕ cross  → blue + tick
  if (down & BUTTON_B) lightbar(d, 0xff, 0x20, 0x30);                              // ○ circle → red
  if (down & BUTTON_Y) lightbar(d, 0x20, 0xff, 0x60);                              // △ tri    → green
  if (down & BUTTON_X) lightbar(d, 0xff, 0x40, 0xd0);                              // □ square → pink
}

static void pad_on_controller_data(uni_hid_device_t* d, uni_controller_t* ctl) {
  if (ctl->klass != UNI_CONTROLLER_CLASS_GAMEPAD) return;
  const uni_gamepad_t* gp = &ctl->gamepad;
  const int64_t now = esp_timer_get_time();

  // timing: report rate and worst gap (radio coexistence shows up here)
  if (s_pad.last_report_us) {
    uint32_t gap_ms = (uint32_t)((now - s_pad.last_report_us) / 1000);
    if (gap_ms > g_metrics.win_max_gap_ms) g_metrics.win_max_gap_ms = gap_ms;
  }
  g_metrics.win_reports++;
  s_pad.reports++;
  s_pad.last_report_us = now;

  const uint16_t down = gp->buttons & ~s_pad.buttons;
  const uint8_t misc_down = gp->misc_buttons & ~s_pad.misc;
  const uint8_t dpad_down = gp->dpad & ~s_pad.dpad;
  if (down || misc_down || dpad_down) {
    s_pad.edges++;
    s_pad.last_edge_us = now;
  }

  s_pad.buttons = gp->buttons;
  s_pad.misc = gp->misc_buttons;
  s_pad.dpad = gp->dpad;
  s_pad.lx = gp->axis_x; s_pad.ly = gp->axis_y;
  s_pad.rx = gp->axis_rx; s_pad.ry = gp->axis_ry;
  s_pad.l2 = gp->brake; s_pad.r2 = gp->throttle;
  s_pad.battery = ctl->battery;
  pad_snapshot_update(&s_pad);

  if (down || misc_down || dpad_down) on_edge(d, gp, down, misc_down, dpad_down);
}

static const uni_property_t* pad_get_property(uni_property_idx_t idx) {
  (void)idx;
  return NULL;
}

static void pad_on_oob_event(uni_platform_oob_event_t event, void* data) {
  switch (event) {
    case UNI_PLATFORM_OOB_GAMEPAD_SYSTEM_BUTTON:
      ESP_LOGI(TAG, "PS button (system) pressed");
      break;
    case UNI_PLATFORM_OOB_BLUETOOTH_ENABLED:
      ESP_LOGI(TAG, "bluetooth scanning=%d", (int)(bool)data);
      break;
    default:
      ESP_LOGI(TAG, "oob event 0x%04x", event);
  }
}

struct uni_platform* pad_get_platform(void) {
  static struct uni_platform plat = {
      .name = "claude-tidbyt-s1",
      .init = pad_init,
      .on_init_complete = pad_on_init_complete,
      .on_device_discovered = pad_on_device_discovered,
      .on_device_connected = pad_on_device_connected,
      .on_device_disconnected = pad_on_device_disconnected,
      .on_device_ready = pad_on_device_ready,
      .on_oob_event = pad_on_oob_event,
      .on_controller_data = pad_on_controller_data,
      .get_property = pad_get_property,
  };
  return &plat;
}
