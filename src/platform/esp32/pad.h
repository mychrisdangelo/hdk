// Controllers via Bluepad32 (BTstack thread): DualSense, DualShock 4, Switch Pro, Joy-Con, others. Turns controller reports into core button presses for the
// shell, keeps a snapshot for the Diagnostics → Controller view, and applies lightbar/rumble effects.
#pragma once
#include <stdint.h>

#include "core/input.h"

struct uni_platform;
struct uni_platform* pad_get_platform(void);

typedef struct {
  pad_state_t state;      // hardware-neutral (core/input.h)
  uint32_t report_hz;     // controller reports per second, last window
  uint32_t max_gap_ms;    // worst gap between reports, last window
  uint32_t presses;       // total button-down edges
  char name[24];
  char found[24];         // last named controller seen while searching ("" = none since the search started)
} pad_info_t;

void pad_info(pad_info_t* out);  // any task
// PLAYER 2 (a second controller; state.connected false when there's none). Any task.
void pad_info2(pad_info_t* out);
// Player 2's lightbar colour + rumble (any task); Switch pads show two player LEDs instead of a colour.
void pad_feedback2(uint8_t r, uint8_t g, uint8_t b, uint16_t rumble_ms);
// Search for new controllers on/off (any task). Off by default once any controller has paired: a paired one
// reconnects with PS without searching, and the radio (shared with WiFi) stays free. PAIR CONTROLLER turns it on.
void pad_set_search(bool on);
// Quiet mode (any task), on while the WiFi setup network is up: the controller STAYS connected, its link goes to
// sniff mode (about 50 reports/s instead of 200-450), searching stops and the coexistence scheduler prefers WiFi,
// so phones can find the setup network. A controller that connects while quiet goes straight to sniff.
void pad_quiet(bool on);
// Bluetooth fully paused (any task): drops the controller and refuses connections. For WiFi setup — the ESP32
// has one radio. Only the user's fallback now (setup screen: phone can't see the network); pad_quiet is the default.
// Off again: paired controllers reconnect with PS.
void pad_pause(bool paused);
// Forget every paired controller (any task): deletes the stored keys, drops the connected one, clears the
// "has paired" flag (so the next boot searches again).
void pad_forget_all(void);
bool pad_paired_once(void);  // has any controller ever paired (NVS flag; cached)
// Saved face layout for a controller kind (pad_kind_t): 0 confirm-bottom, 1 confirm-right, -1 none saved. Any task.
int pad_layout_load(int kind);
void pad_layout_save(int kind, int layout);
// Any task: set lightbar colour (remembered across reconnects) and optionally rumble. Controllers without a
// lightbar (Switch) show the colour as a player-LED pattern (core/padmap.h); no rumble motor = no rumble.
void pad_feedback(uint8_t r, uint8_t g, uint8_t b, uint16_t rumble_ms);
