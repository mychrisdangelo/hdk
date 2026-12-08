#include "core/ui/view_diag_pad.h"

// Palette (matches docs/assets/pixel.js)
#define C_WIFI rgb(60, 220, 130)
#define C_BT rgb(90, 170, 255)
#define C_HTTP rgb(255, 255, 255)
#define C_KEY rgb(220, 220, 230)
#define C_ORANGE rgb(255, 138, 61)
#define C_CROSS rgb(90, 170, 255)
#define C_CIRCLE rgb(255, 90, 106)
#define C_TRIANGLE rgb(60, 220, 130)
#define C_SQUARE rgb(255, 111, 216)
#define C_STICK_BOX rgb(8, 8, 12)
#define C_STICK_DOT rgb(255, 210, 60)
#define C_RATE rgb(120, 90, 255)
#define UNLIT_PERCENT 10

static void key(fb_t* fb, int x, int y, int w, int h, bool lit, rgb_t c) {
  fb_rect(fb, x, y, w, h, lit ? c : rgb_dim(c, UNLIT_PERCENT));
}

static void stick(fb_t* fb, int cx, int cy, int16_t ax, int16_t ay, bool pressed) {
  fb_rect(fb, cx - 4, cy - 4, 9, 9, C_STICK_BOX);
  int dx = ax * 4 / PAD_AXIS_MAX, dy = ay * 4 / PAD_AXIS_MAX;
  if (pressed) fb_rect(fb, cx + dx - 1, cy + dy - 1, 3, 3, rgb(255, 255, 255));
  else fb_px(fb, cx + dx, cy + dy, C_STICK_DOT);
}

static void battery(fb_t* fb, uint8_t level, bool connected) {
  // 6x2 gauge at top-right; red under 20%
  fb_rect(fb, 58, 0, 6, 2, rgb(20, 20, 24));
  if (!connected || level == PAD_BATTERY_UNKNOWN) return;
  int w = (level * 6 + 253) / 254;
  fb_rect(fb, 58, 0, w > 6 ? 6 : w, 2, level < 51 ? rgb(255, 60, 60) : C_WIFI);
}

void view_diag_pad(fb_t* fb, const pad_state_t* p, const diag_status_t* st, uint32_t now_ms) {
  const uint32_t b = p->buttons;
  fb_clear(fb);
  // status row: wifi · bt (blinks while scanning) · http activity · battery
  key(fb, 0, 0, 2, 2, st->wifi_up, C_WIFI);
  key(fb, 3, 0, 2, 2, p->connected || (now_ms / 250) % 2, C_BT);
  key(fb, 6, 0, 2, 2, st->http_active, C_HTTP);
  battery(fb, p->battery, p->connected);
  // shoulders + analog triggers
  key(fb, 0, 4, 10, 1, b & BTN_L1, rgb(200, 200, 210));
  key(fb, 54, 4, 10, 1, b & BTN_R1, rgb(200, 200, 210));
  int l2 = p->l2 * 10 / (PAD_TRIGGER_MAX + 1), r2 = p->r2 * 10 / (PAD_TRIGGER_MAX + 1);
  fb_rect(fb, 0, 6, l2, 1, C_ORANGE);
  fb_rect(fb, 64 - r2, 6, r2, 1, C_ORANGE);
  // create · PS · options
  key(fb, 22, 4, 3, 2, b & BTN_CREATE, rgb(200, 200, 210));
  key(fb, 39, 4, 3, 2, b & BTN_OPTIONS, rgb(200, 200, 210));
  key(fb, 30, 7, 4, 3, b & BTN_PS, C_ORANGE);
  // d-pad
  key(fb, 8, 12, 3, 3, b & BTN_UP, C_KEY);
  key(fb, 8, 20, 3, 3, b & BTN_DOWN, C_KEY);
  key(fb, 4, 16, 3, 3, b & BTN_LEFT, C_KEY);
  key(fb, 12, 16, 3, 3, b & BTN_RIGHT, C_KEY);
  // face buttons: △ top, ○ right, ✕ bottom, □ left
  key(fb, 53, 12, 3, 3, b & BTN_TRIANGLE, C_TRIANGLE);
  key(fb, 57, 16, 3, 3, b & BTN_CIRCLE, C_CIRCLE);
  key(fb, 53, 20, 3, 3, b & BTN_CROSS, C_CROSS);
  key(fb, 49, 16, 3, 3, b & BTN_SQUARE, C_SQUARE);
  // sticks
  stick(fb, 24, 21, p->lx, p->ly, b & BTN_L3);
  stick(fb, 39, 21, p->rx, p->ry, b & BTN_R3);
  // report-rate bar: dips = radio contention
  int w = (int)(st->report_hz / 4);
  fb_rect(fb, 0, 31, w > 64 ? 64 : w, 1, C_RATE);
}
