// Shared look for every screen: the palette, and buttons drawn / named by ROLE for the connected controller.
// Apps draw with these so a new app looks like the others without copying colour constants around.
#pragma once
#include "core/app.h"
#include "core/ui/btn.h"
#include "core/ui/fb.h"
#include "core/ui/text.h"

#define C_WHITE rgb(230, 230, 238)
#define C_DIM rgb(110, 110, 125)
#define C_FAINT rgb(45, 45, 55)
#define C_ORANGE rgb(255, 138, 61)
#define C_AMBER rgb(255, 176, 61)
#define C_BLUE rgb(90, 170, 255)
#define C_GREEN rgb(61, 220, 132)
#define C_PINK rgb(255, 111, 216)
#define C_MAGENTA rgb(255, 61, 200)
#define C_YELLOW rgb(255, 210, 61)
#define C_RED rgb(255, 90, 106)
#define C_CYAN rgb(80, 200, 220)
#define C_RULE rgb(60, 60, 72)
#define C_SELECT rgb(28, 36, 60)  // the soft highlight bar behind a selected row (menus, lists)

// Buttons on screen follow the connected controller (shapes on a DualSense, letters on a Switch pad) and its
// face layout setting. Views name ROLES (BTN_CROSS = confirm, BTN_CIRCLE = back); core/padmap.h does the rest.
void ui_role_btn(const app_t* app, fb_t* fb, int x, int y, button_t role, rgb_t c);
const char* ui_role_name(const app_t* app, button_t role);
