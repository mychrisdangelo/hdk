#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DISPLAY_MAX_BRIGHTNESS 100
#define DISPLAY_MIN_BRIGHTNESS 1
#define DISPLAY_DEFAULT_BRIGHTNESS 30

#ifdef __cplusplus
extern "C" {
#endif

int display_initialize();

void display_shutdown();

void display_draw(const uint8_t *pix, int width, int height, int channels,
                  int ixR, int ixG, int ixB);

void display_clear();

// ---- Frame push with timing. Writes a 64x32 RGB888 frame into the DMA bit-planes and flips the double buffer.
// The flip waits for the panel scan to wrap (twice, ~1.5 refresh periods), but sleeps instead of spinning (see
// display.cpp), so other tasks on the core run meanwhile.
typedef struct {
  uint32_t pushed;       // frames written + flipped
  uint32_t draw_us_max;  // pixel write time, max since the last display_stats() call
  uint32_t flip_us_max;  // flip wait (sleeping, not spinning), max since the last call
  uint32_t refresh_hz;   // panel scan rate the HUB75 driver settled on
  uint32_t flip_us_total; // all flip waits since boot (sleeping): the shell subtracts it from its frame work time
  uint32_t dma_bytes;    // internal DMA-capable RAM the panel's bit-planes + descriptors took at begin()
} display_stats_t;

void display_push(const uint8_t *rgb);
void display_set_order(const char *order);  // "rgb" normal; "brg" = wires get (b, r, g)
// The panel's hardware brightness: HUB75 OE time 1..64 (SETTINGS brightness steps map onto it). No per-pixel cost.
void display_set_brightness(int oe);
// Per-colour gains in % (SETTINGS colour balance): applied to the source colour before the colour order, through
// three 256-byte tables rebuilt only when a gain changes. 100/100/100 = the pixels as drawn.
void display_set_gains(uint8_t r_pct, uint8_t g_pct, uint8_t b_pct);
// Snapshot; resets the *_max fields.
void display_stats(display_stats_t *out);
uint32_t display_flip_us_total(void);  // running total of flip waits (µs, wraps): cheap, no reset

#ifdef __cplusplus
}
#endif
