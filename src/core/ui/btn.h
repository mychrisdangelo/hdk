// On-screen button for a role, the way the connected controller prints it: PlayStation shapes (✕ ○ □ △) or
// Switch letters (A B X Y). The ONE place views turn a role into pixels; names in text come from
// padmap_button_name(). See core/padmap.h for roles vs positions.
#pragma once
#include "core/padmap.h"
#include "core/ui/fb.h"

#define BTN_CELL 5  // every button fits a 5x5 cell (shape glyph, or a 3x5 letter centred in it)

// Draws the face button for `role` (BTN_CROSS = confirm, BTN_CIRCLE = back, BTN_SQUARE, BTN_TRIANGLE) in the
// 5x5 cell at (x, y). Other roles draw nothing.
void btn_draw(fb_t* fb, int x, int y, pad_kind_t kind, face_layout_t layout, button_t role, rgb_t c);
