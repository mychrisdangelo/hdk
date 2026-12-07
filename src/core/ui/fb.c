#include "core/ui/fb.h"

#include <stdio.h>
#include <string.h>

rgb_t rgb_dim(rgb_t c, int percent) {
  return rgb((uint8_t)(c.r * percent / 100), (uint8_t)(c.g * percent / 100), (uint8_t)(c.b * percent / 100));
}

void fb_clear(fb_t* fb) { memset(fb->px, 0, sizeof(fb->px)); }

void fb_px(fb_t* fb, int x, int y, rgb_t c) {
  if (x < 0 || y < 0 || x >= FB_W || y >= FB_H) return;
  uint8_t* p = &fb->px[(y * FB_W + x) * 3];
  p[0] = c.r;
  p[1] = c.g;
  p[2] = c.b;
}

rgb_t fb_get(const fb_t* fb, int x, int y) {
  if (x < 0 || y < 0 || x >= FB_W || y >= FB_H) return rgb(0, 0, 0);
  const uint8_t* p = &fb->px[(y * FB_W + x) * 3];
  return rgb(p[0], p[1], p[2]);
}

void fb_rect(fb_t* fb, int x, int y, int w, int h, rgb_t c) {
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) fb_px(fb, x + i, y + j, c);
}

size_t fb_to_ppm(const fb_t* fb, uint8_t* out, size_t cap) {
  char hdr[16];
  int n = snprintf(hdr, sizeof(hdr), "P6\n%d %d\n255\n", FB_W, FB_H);
  if (n < 0 || cap < (size_t)n + FB_BYTES) return 0;
  memcpy(out, hdr, (size_t)n);
  memcpy(out + n, fb->px, FB_BYTES);
  return (size_t)n + FB_BYTES;
}
