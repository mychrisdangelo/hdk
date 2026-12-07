#include "core/settings.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

// HUB75 OE time per step (1..64). Roughly 1.5x per step so each press looks like the same change; step 3 (7) is
// what the firmware always used. 40 of 64 is the top: brighter than any room needs, and below the range where
// this panel driver starts to ghost and the 5 V supply works hardest.
static const uint8_t PANEL[SET_BRIGHT_STEPS] = {1, 2, 4, 7, 11, 17, 26, 40};
static const uint8_t SAVER_MIN[SET_SAVER_CHOICES] = {0, 5, 15, 30, 60};
static const uint8_t OFF_MIN[SET_OFF_CHOICES] = {0, 30, 60, 120};
static const char* const SPEEDS[SET_SPEED_CHOICES] = {"SLOW", "NORMAL", "FAST"};

void settings_defaults(settings_t* s) {
  memset(s, 0, sizeof(*s));
  s->brightness = SET_BRIGHT_DEFAULT;
  s->gain[0] = s->gain[1] = s->gain[2] = SET_GAIN_MAX;
  s->saver_after = 0;  // never: the screen keeps showing Claude unless you ask
  s->off_after = 0;
  s->text_speed = 1;
  s->rumble = true;
}

static uint8_t clamp_gain(uint8_t g) {
  if (g < SET_GAIN_MIN) g = SET_GAIN_MIN;
  if (g > SET_GAIN_MAX) g = SET_GAIN_MAX;
  return (uint8_t)(SET_GAIN_MIN + (g - SET_GAIN_MIN) / SET_GAIN_STEP * SET_GAIN_STEP);  // round down to a step
}

bool settings_sanitize(settings_t* s) {
  settings_t was = *s;
  if (s->brightness >= SET_BRIGHT_STEPS) s->brightness = SET_BRIGHT_STEPS - 1;
  for (int i = 0; i < 3; i++) s->gain[i] = clamp_gain(s->gain[i]);
  if (s->saver_after >= SET_SAVER_CHOICES) s->saver_after = 0;
  if (s->off_after >= SET_OFF_CHOICES) s->off_after = 0;
  if (s->text_speed >= SET_SPEED_CHOICES) s->text_speed = 1;
  s->rumble = s->rumble ? true : false;
  return memcmp(&was, s, sizeof(was)) != 0;
}

int settings_panel_brightness(uint8_t step) { return PANEL[step < SET_BRIGHT_STEPS ? step : SET_BRIGHT_STEPS - 1]; }
uint8_t settings_saver_minutes(uint8_t i) { return SAVER_MIN[i < SET_SAVER_CHOICES ? i : 0]; }
uint8_t settings_off_minutes(uint8_t i) { return OFF_MIN[i < SET_OFF_CHOICES ? i : 0]; }
uint32_t settings_saver_ms(const settings_t* s) { return (uint32_t)settings_saver_minutes(s->saver_after) * 60000u; }
uint32_t settings_off_ms(const settings_t* s) { return (uint32_t)settings_off_minutes(s->off_after) * 60000u; }
const char* settings_speed_name(uint8_t speed) { return SPEEDS[speed < SET_SPEED_CHOICES ? speed : 1]; }

int settings_speed_from_name(const char* s) {
  for (int i = 0; s && i < SET_SPEED_CHOICES; i++) {
    const char *a = s, *b = SPEEDS[i];
    while (*a && *b && toupper((unsigned char)*a) == *b) a++, b++;
    if (!*a && !*b) return i;
  }
  return -1;
}

int settings_saver_index(int minutes) {
  for (int i = 0; i < SET_SAVER_CHOICES; i++)
    if (SAVER_MIN[i] == minutes) return i;
  return -1;
}

int settings_off_index(int minutes) {
  for (int i = 0; i < SET_OFF_CHOICES; i++)
    if (OFF_MIN[i] == minutes) return i;
  return -1;
}

static bool step(uint8_t* v, int dir, int lo, int hi, int by) {
  int n = (int)*v + dir * by;
  if (n < lo) n = lo;
  if (n > hi) n = hi;
  if (n == *v) return false;
  *v = (uint8_t)n;
  return true;
}

bool settings_step_brightness(settings_t* s, int dir) { return step(&s->brightness, dir, 0, SET_BRIGHT_STEPS - 1, 1); }
bool settings_step_gain(settings_t* s, int ch, int dir) {
  return ch >= 0 && ch < 3 && step(&s->gain[ch], dir, SET_GAIN_MIN, SET_GAIN_MAX, SET_GAIN_STEP);
}
bool settings_step_saver(settings_t* s, int dir) { return step(&s->saver_after, dir, 0, SET_SAVER_CHOICES - 1, 1); }
bool settings_step_off(settings_t* s, int dir) { return step(&s->off_after, dir, 0, SET_OFF_CHOICES - 1, 1); }
bool settings_step_speed(settings_t* s, int dir) { return step(&s->text_speed, dir, 0, SET_SPEED_CHOICES - 1, 1); }

void settings_pack(const settings_t* s, uint8_t out[SET_PACKED_LEN]) {
  out[0] = SET_PACKED_VERSION;
  out[1] = s->brightness;
  out[2] = s->gain[0];
  out[3] = s->gain[1];
  out[4] = s->gain[2];
  out[5] = s->saver_after;
  out[6] = s->off_after;
  out[7] = s->text_speed;
  out[8] = s->rumble ? 1 : 0;
}

bool settings_unpack(settings_t* s, const uint8_t* in, size_t len) {
  settings_defaults(s);
  if (!in || len != SET_PACKED_LEN || in[0] != SET_PACKED_VERSION) return false;
  s->brightness = in[1];
  s->gain[0] = in[2];
  s->gain[1] = in[3];
  s->gain[2] = in[4];
  s->saver_after = in[5];
  s->off_after = in[6];
  s->text_speed = in[7];
  s->rumble = in[8] != 0;
  settings_sanitize(s);
  return true;
}

static void minutes_text(char* out, size_t n, uint8_t m) {
  if (!m) snprintf(out, n, "never");
  else if (m % 60 == 0) snprintf(out, n, "%uh", (unsigned)(m / 60));
  else snprintf(out, n, "%um", (unsigned)m);
}

void settings_describe(const settings_t* s, char* out, size_t n) {
  char sv[8], of[8];
  minutes_text(sv, sizeof(sv), settings_saver_minutes(s->saver_after));
  minutes_text(of, sizeof(of), settings_off_minutes(s->off_after));
  snprintf(out, n, "bright %u/%u gains %u/%u/%u saver %s off %s speed %s rumble %s", (unsigned)s->brightness + 1,
           (unsigned)SET_BRIGHT_STEPS, (unsigned)s->gain[0], (unsigned)s->gain[1], (unsigned)s->gain[2], sv, of,
           settings_speed_name(s->text_speed), s->rumble ? "on" : "off");
}
