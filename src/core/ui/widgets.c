#include "core/ui/widgets.h"

void ui_role_btn(const app_t* app, fb_t* fb, int x, int y, button_t role, rgb_t c) {
  pad_kind_t k = app_pad_kind(app);
  btn_draw(fb, x, y, k, app_face_layout(app, k), role, c);
}

const char* ui_role_name(const app_t* app, button_t role) {
  pad_kind_t k = app_pad_kind(app);
  return padmap_button_name(k, app_face_layout(app, k), role);
}
