// Hardware-neutral controller model. Platform adapters (Bluepad32, sim keyboard) translate into this.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
  BTN_UP = 1u << 0,
  BTN_DOWN = 1u << 1,
  BTN_LEFT = 1u << 2,
  BTN_RIGHT = 1u << 3,
  BTN_CROSS = 1u << 4,     // ✕ select / allow
  BTN_CIRCLE = 1u << 5,    // ○ back
  BTN_SQUARE = 1u << 6,    // □ details
  BTN_TRIANGLE = 1u << 7,  // △ deny
  BTN_L1 = 1u << 8,
  BTN_R1 = 1u << 9,
  BTN_L2 = 1u << 10,  // digital click; analog value in pad_state_t.l2
  BTN_R2 = 1u << 11,
  BTN_L3 = 1u << 12,  // stick clicks
  BTN_R3 = 1u << 13,
  BTN_CREATE = 1u << 14,
  BTN_OPTIONS = 1u << 15,
  BTN_PS = 1u << 16,
  BTN_MUTE = 1u << 17,
} button_t;

// Which controller is connected. Bluepad32 reports face buttons BY POSITION (bottom = BTN_CROSS, right =
// BTN_CIRCLE, left = BTN_SQUARE, top = BTN_TRIANGLE) for every brand; core/padmap.h turns those positions into
// roles (confirm / back / ...) per kind and the user's layout setting, and names them for the screen.
// 0 = DualSense so a zeroed pad_state_t (sim, tests, nothing ever connected) keeps the PlayStation look.
typedef enum {
  PAD_KIND_DUALSENSE = 0,
  PAD_KIND_DUALSHOCK4,
  PAD_KIND_SWITCH_PRO,  // Switch Pro Controller (and the Switch Online SNES pad: same parser)
  PAD_KIND_JOYCON,      // one Joy-Con held sideways (Bluepad32 treats each as its own controller)
  PAD_KIND_OTHER,       // Xbox, 8BitDo, generic HID...
  PAD_KIND_COUNT
} pad_kind_t;

#define PAD_AXIS_MAX 512      // sticks: -512..511 (y down is positive)
#define PAD_TRIGGER_MAX 1023  // l2/r2: 0..1023
#define PAD_BATTERY_UNKNOWN 255

typedef struct {
  bool connected;
  uint32_t buttons;  // bitmask of button_t
  int16_t lx, ly, rx, ry;
  uint16_t l2, r2;
  uint8_t battery;  // 0..254, PAD_BATTERY_UNKNOWN
  uint8_t kind;     // pad_kind_t of the connected (or last connected) controller
} pad_state_t;
