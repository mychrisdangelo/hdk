// The Tidbyt's back button on the device: reset reason + NVS "ctreset" for restart counting, the GPIO for direct
// presses, and the wipe behind RESET EVERYTHING. Decisions live in core/back_button.c.
#pragma once
#include <stdint.h>

#include "core/app.h"

// In shell_start, BEFORE the saved computers / layouts are loaded and before WiFi starts: reads why the chip
// restarted, counts quick restarts, and wipes now if a reset was confirmed (so nothing old gets loaded).
void backbtn_boot(void);
// Every shell loop: samples the GPIO (Gen1), settles the restart count, arms the yes-by-restart, and hands the
// boot's answer to the app once the device is up.
void backbtn_loop(app_t* app, uint32_t now, fx_list_t* fx);
// FX_RESET_ALL: mark "wipe" in NVS and restart; backbtn_boot does the wipe.
void backbtn_reset_all(void);
