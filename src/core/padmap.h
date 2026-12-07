// Controller mapping + names, per controller kind (pure C; unit-tested).
//
// Bluepad32 hands us face buttons BY POSITION for every brand (bottom = BTN_CROSS, right = BTN_CIRCLE,
// left = BTN_SQUARE, top = BTN_TRIANGLE; Nintendo's B/A/Y/X arrive in those same spots). The app speaks in
// ROLES with DualSense names: BTN_CROSS = confirm/yes, BTN_CIRCLE = back, BTN_SQUARE = wait for me,
// BTN_TRIANGLE = secondary, BTN_PS = menu, BTN_CREATE = controller test. This module is the one place that
//   1. turns physical buttons into roles (padmap_to_roles), per kind + the face layout setting, and
//   2. names a role as it is printed on the connected controller (padmap_button_name / padmap_face_letter),
// so views never branch on the controller brand.
//
// Face layout (a setting per controller kind, saved by the shell):
//   FACE_CONFIRM_BOTTOM  bottom button confirms, right goes back  (PlayStation outside Japan, Xbox)
//   FACE_CONFIRM_RIGHT   right button confirms, bottom goes back  (Nintendo: A is on the right; PlayStation Japan)
// Defaults: Switch Pro + Joy-Con → RIGHT (A = yes, B = back, like the Switch's own menus); others → BOTTOM.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"

typedef enum { FACE_CONFIRM_BOTTOM = 0, FACE_CONFIRM_RIGHT = 1 } face_layout_t;

bool padmap_is_nintendo(pad_kind_t kind);         // Switch Pro / Joy-Con: letters (A B X Y) instead of shapes
bool padmap_has_lightbar(pad_kind_t kind);        // DualSense / DualShock 4; others get player LEDs or nothing
face_layout_t padmap_default_layout(pad_kind_t kind);

// Physical buttons (bitmask, as pad.c reports them) → role bits for app_on_press. Swaps ✕/○ for
// FACE_CONFIRM_RIGHT; on Switch kinds Capture (BTN_MUTE) acts as Create; on a Joy-Con (no Home on the left
// one) the Create spot (Home on the right Joy-Con, − on the left) opens the menu.
uint32_t padmap_to_roles(pad_kind_t kind, face_layout_t layout, uint32_t raw);
// Where the button for a role sits (BTN_CROSS bottom, BTN_CIRCLE right...). Non-face roles map to themselves.
button_t padmap_role_position(face_layout_t layout, button_t role);

// The role's button as printed on this controller, upper case for the 3x5 font:
//   DualSense: CROSS CIRCLE SQUARE TRIANGLE PS CREATE OPTIONS · Switch: A B Y X HOME MINUS PLUS ZL ZR
const char* padmap_button_name(pad_kind_t kind, face_layout_t layout, button_t role);
// Nintendo face letter for a role ('A'), or 0 when the controller has shapes (draw a glyph instead).
char padmap_face_letter(pad_kind_t kind, face_layout_t layout, button_t role);

const char* padmap_kind_name(pad_kind_t kind);  // "DUALSENSE", "SWITCH PRO", "JOY-CON"... (screen)
const char* padmap_kind_id(pad_kind_t kind);    // "dualsense", "switch_pro"... (logs, NVS keys, API)
int padmap_kind_from_id(const char* id);        // -1 if unknown
// The layout setting in words, as the settings screen shows it ("NINTENDO" / "PLAYSTATION" / "JAPAN").
const char* padmap_layout_name(pad_kind_t kind, face_layout_t layout);

// Controllers without a lightbar (Switch): the app's lightbar colour as a player-LED pattern (bits 0..3 =
// LEDs 1..4): needs you = all four, working = two, done = three, stop/error = outer two, idle = one.
uint8_t padmap_player_leds(uint32_t rgb);
