#include "core/padmap.h"

#include <string.h>

#include "core/log.h"

static const char* TAG = "padmap";

static const struct {
  const char* id;
  const char* name;
} KINDS[PAD_KIND_COUNT] = {
    [PAD_KIND_DUALSENSE] = {"dualsense", "DUALSENSE"},
    [PAD_KIND_DUALSHOCK4] = {"dualshock4", "DUALSHOCK 4"},
    [PAD_KIND_SWITCH_PRO] = {"switch_pro", "SWITCH PRO"},
    [PAD_KIND_JOYCON] = {"joycon", "JOY-CON"},
    [PAD_KIND_OTHER] = {"other", "CONTROLLER"},
};

static pad_kind_t valid(pad_kind_t k) { return (unsigned)k < PAD_KIND_COUNT ? k : PAD_KIND_OTHER; }

bool padmap_is_nintendo(pad_kind_t kind) { return kind == PAD_KIND_SWITCH_PRO || kind == PAD_KIND_JOYCON; }

bool padmap_has_lightbar(pad_kind_t kind) { return kind == PAD_KIND_DUALSENSE || kind == PAD_KIND_DUALSHOCK4; }

face_layout_t padmap_default_layout(pad_kind_t kind) {
  return padmap_is_nintendo(kind) ? FACE_CONFIRM_RIGHT : FACE_CONFIRM_BOTTOM;
}

static uint32_t swap_bits(uint32_t v, uint32_t a, uint32_t b) {
  uint32_t out = v & ~(a | b);
  if (v & a) out |= b;
  if (v & b) out |= a;
  return out;
}

uint32_t padmap_to_roles(pad_kind_t kind, face_layout_t layout, uint32_t raw) {
  uint32_t r = raw;
  if (layout == FACE_CONFIRM_RIGHT) r = swap_bits(r, BTN_CROSS, BTN_CIRCLE);
  if (padmap_is_nintendo(kind) && (r & BTN_MUTE)) r = (r & ~BTN_MUTE) | BTN_CREATE;  // Capture → Create
  if (kind == PAD_KIND_JOYCON && (r & BTN_CREATE)) r = (r & ~BTN_CREATE) | BTN_PS;   // Home (R) / − (L) → menu
  return r;
}

button_t padmap_role_position(face_layout_t layout, button_t role) {
  if (layout == FACE_CONFIRM_RIGHT) {
    if (role == BTN_CROSS) return BTN_CIRCLE;
    if (role == BTN_CIRCLE) return BTN_CROSS;
  }
  return role;
}

char padmap_face_letter(pad_kind_t kind, face_layout_t layout, button_t role) {
  if (!padmap_is_nintendo(kind)) return 0;
  // Switch letters by position (a sideways Joy-Con follows the same positions, as the Switch itself does).
  switch (padmap_role_position(layout, role)) {
    case BTN_CROSS: return 'B';     // bottom
    case BTN_CIRCLE: return 'A';    // right
    case BTN_SQUARE: return 'Y';    // left
    case BTN_TRIANGLE: return 'X';  // top
    default: return 0;
  }
}

const char* padmap_button_name(pad_kind_t kind, face_layout_t layout, button_t role) {
  kind = valid(kind);
  if (padmap_is_nintendo(kind)) {
    switch (padmap_role_position(layout, role)) {
      case BTN_CROSS: return "B";
      case BTN_CIRCLE: return "A";
      case BTN_SQUARE: return "Y";
      case BTN_TRIANGLE: return "X";
      case BTN_PS: return kind == PAD_KIND_JOYCON ? "HOME/-" : "HOME";  // left Joy-Con has no Home: − opens it
      case BTN_CREATE: return "MINUS";
      case BTN_OPTIONS: return "PLUS";
      case BTN_L1: return "L";
      case BTN_R1: return "R";
      case BTN_L2: return "ZL";
      case BTN_R2: return "ZR";
      default: break;
    }
  }
  switch (padmap_role_position(layout, role)) {
    case BTN_CROSS: return "CROSS";
    case BTN_CIRCLE: return "CIRCLE";
    case BTN_SQUARE: return "SQUARE";
    case BTN_TRIANGLE: return "TRIANGLE";
    case BTN_PS: return kind == PAD_KIND_OTHER ? "HOME" : "PS";
    case BTN_CREATE: return kind == PAD_KIND_DUALSHOCK4 ? "SHARE" : kind == PAD_KIND_OTHER ? "SELECT" : "CREATE";
    case BTN_OPTIONS: return kind == PAD_KIND_OTHER ? "START" : "OPTIONS";
    case BTN_L1: return "L1";
    case BTN_R1: return "R1";
    case BTN_L2: return "L2";
    case BTN_R2: return "R2";
    case BTN_UP: return "UP";
    case BTN_DOWN: return "DOWN";
    case BTN_LEFT: return "LEFT";
    case BTN_RIGHT: return "RIGHT";
    default: return "?";
  }
}

const char* padmap_kind_name(pad_kind_t kind) { return KINDS[valid(kind)].name; }
const char* padmap_kind_id(pad_kind_t kind) { return KINDS[valid(kind)].id; }

int padmap_kind_from_id(const char* id) {
  if (!id) return -1;
  for (int k = 0; k < PAD_KIND_COUNT; k++)
    if (!strcmp(KINDS[k].id, id)) return k;
  LOG_W(TAG, "unknown controller kind '%s'", id);
  return -1;
}

const char* padmap_layout_name(pad_kind_t kind, face_layout_t layout) {
  (void)kind;  // say what it does, not where it comes from
  return layout == FACE_CONFIRM_RIGHT ? "RIGHT = YES" : "BOTTOM = YES";
}

uint8_t padmap_player_leds(uint32_t rgb) {
  uint8_t r = (uint8_t)(rgb >> 16), g = (uint8_t)(rgb >> 8), b = (uint8_t)rgb;
  if (r >= 0xc0 && b >= 0x80) return 0x0f;              // magenta: Claude needs you
  if (r >= 0xc0 && g >= 0x60 && b < 0x40) return 0x03;  // orange: working
  if (g >= 0xa0 && r < 0x80) return 0x07;               // green: done
  if (r >= 0xc0) return 0x09;                           // red: stopped / crash
  return 0x01;                                          // blue / dim: idle
}

uint32_t padmap_stick_dirs(int lx, int ly, uint32_t prev) {
  const int ax = lx < 0 ? -lx : lx, ay = ly < 0 ? -ly : ly;
  // keep the current direction while its axis stays past the release point
  if ((prev & BTN_LEFT) && lx < -PADMAP_STICK_OFF) return BTN_LEFT;
  if ((prev & BTN_RIGHT) && lx > PADMAP_STICK_OFF) return BTN_RIGHT;
  if ((prev & BTN_UP) && ly < -PADMAP_STICK_OFF) return BTN_UP;
  if ((prev & BTN_DOWN) && ly > PADMAP_STICK_OFF) return BTN_DOWN;
  if (ax < PADMAP_STICK_ON && ay < PADMAP_STICK_ON) return 0;
  if (ax >= ay) return lx < 0 ? BTN_LEFT : BTN_RIGHT;
  return ly < 0 ? BTN_UP : BTN_DOWN;
}
