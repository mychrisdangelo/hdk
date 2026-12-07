#include "core/ui/btn.h"

#include "core/ui/text.h"

void btn_draw(fb_t* fb, int x, int y, pad_kind_t kind, face_layout_t layout, button_t role, rgb_t c) {
  char letter = padmap_face_letter(kind, layout, role);
  if (letter) {
    char s[2] = {letter, 0};
    text_draw(fb, x + 1, y, s, c);
    return;
  }
  switch (padmap_role_position(layout, role)) {  // shapes follow the physical button (○ confirms in RIGHT = YES)
    case BTN_CROSS: glyph_draw(fb, x, y, GLYPH_CROSS, c); break;
    case BTN_CIRCLE: glyph_draw(fb, x, y, GLYPH_CIRCLE, c); break;
    case BTN_SQUARE: glyph_draw(fb, x, y, GLYPH_SQUARE, c); break;
    case BTN_TRIANGLE: glyph_draw(fb, x, y, GLYPH_TRIANGLE, c); break;
    default: break;
  }
}
