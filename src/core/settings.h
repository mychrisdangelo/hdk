// SETTINGS: this unit's user preferences (the SETTINGS app on the PS menu, the web page's Settings section, and
// GET/POST /api/v1/settings). Pure data + rules here; the app (core/apps/settings_app.c) changes them, the shell
// applies the display ones (brightness, colour gains) and saves the lot (FX_SETTINGS → NVS "ctset"/"v1").
//
//   brightness      0..SET_BRIGHT_STEPS-1, the panel's hardware brightness (HUB75 OE time); never fully off
//   gain[r,g,b]     50..100 %, per colour, to match one Tidbyt's whites to another's (panels differ by batch)
//   saver_after     idle minutes before the SCREENSAVER starts by itself (0 = never)
//   off_after       idle minutes before the panel goes dark (0 = never)
//   text_speed      the big-text READ view's scroll speed (the same ↑/↓ there changes it)
//   rumble          controller rumble on/off (games, prompts, ticks); the light bar always follows
//
// The colour order (which wire gets which colour) stays its own setting (app->display_order, FX_DISPLAY,
// NVS "ctdisp") because it is a fact about the panel, not a preference; the SETTINGS app shows it as a row.
// Pure C: no ESP-IDF here.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SET_BRIGHT_STEPS 8
#define SET_BRIGHT_DEFAULT 3    // = the firmware's brightness before this setting existed (OE 7 of 64)
#define SET_GAIN_MIN 50         // %: a colour can be turned down to half, never off
#define SET_GAIN_MAX 100
#define SET_GAIN_STEP 5
#define SET_SAVER_CHOICES 5     // OFF 5 15 30 60 minutes
#define SET_OFF_CHOICES 4       // OFF 30 60 120 minutes
#define SET_SPEED_CHOICES 3     // SLOW NORMAL FAST
#define SET_PACKED_LEN 9        // settings_pack's byte count (NVS blob)
#define SET_PACKED_VERSION 1

typedef struct {
  uint8_t brightness;  // 0..SET_BRIGHT_STEPS-1
  uint8_t gain[3];     // r, g, b in % (SET_GAIN_MIN..SET_GAIN_MAX, multiples of SET_GAIN_STEP)
  uint8_t saver_after; // index into the saver choices
  uint8_t off_after;   // index into the screen-off choices
  uint8_t text_speed;  // 0 slow · 1 normal · 2 fast
  bool rumble;
} settings_t;

void settings_defaults(settings_t* s);
// Clamp every field into range (anything loaded from NVS or sent by the page goes through this). Returns true
// if something had to change.
bool settings_sanitize(settings_t* s);

// The panel's hardware brightness for a step: HUB75 OE time, 1..64 (the driver's setPanelBrightness range).
int settings_panel_brightness(uint8_t step);
uint32_t settings_saver_ms(const settings_t* s);  // 0 = never
uint32_t settings_off_ms(const settings_t* s);    // 0 = never
uint8_t settings_saver_minutes(uint8_t index);
uint8_t settings_off_minutes(uint8_t index);
const char* settings_speed_name(uint8_t speed);  // "SLOW" | "NORMAL" | "FAST"
int settings_speed_from_name(const char* s);     // -1: not a speed ("slow" / "normal" / "fast", any case)
// Index of a minutes value among the choices (-1: not one of them).
int settings_saver_index(int minutes);
int settings_off_index(int minutes);

// Step a field by dir (-1 / +1), clamped (no wrap: the ends are the ends). Returns true if it changed.
bool settings_step_brightness(settings_t* s, int dir);
bool settings_step_gain(settings_t* s, int channel, int dir);
bool settings_step_saver(settings_t* s, int dir);
bool settings_step_off(settings_t* s, int dir);
bool settings_step_speed(settings_t* s, int dir);

// NVS form: [version, brightness, gain r, g, b, saver, off, speed, rumble]. unpack returns false (and leaves the
// defaults) for an unknown version or length; values are sanitized either way.
void settings_pack(const settings_t* s, uint8_t out[SET_PACKED_LEN]);
bool settings_unpack(settings_t* s, const uint8_t* in, size_t len);

// One-line summary for logs ("bright 4/8 gains 100/95/100 saver 15m off 1h speed NORMAL rumble on").
void settings_describe(const settings_t* s, char* out, size_t n);
