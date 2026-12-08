// 64x32 RGB888 framebuffer + primitives. Pure C; identical on device and host.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define FB_W 64
#define FB_H 32
#define FB_BYTES (FB_W * FB_H * 3)

typedef struct {
  uint8_t px[FB_BYTES];
} fb_t;

typedef struct {
  uint8_t r, g, b;
} rgb_t;

static inline rgb_t rgb(uint8_t r, uint8_t g, uint8_t b) { return (rgb_t){r, g, b}; }
rgb_t rgb_dim(rgb_t c, int percent);

void fb_clear(fb_t* fb);
void fb_px(fb_t* fb, int x, int y, rgb_t c);  // clipped
rgb_t fb_get(const fb_t* fb, int x, int y);   // black if out of range
void fb_rect(fb_t* fb, int x, int y, int w, int h, rgb_t c);
// Writes binary PPM (P6) into out; returns bytes written (needs FB_BYTES + 16).
size_t fb_to_ppm(const fb_t* fb, uint8_t* out, size_t cap);
