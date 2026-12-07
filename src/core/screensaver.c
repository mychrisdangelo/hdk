// SCREENSAVER scenes. All integer math, a 65-entry quarter-sine table, no images, no allocation, small stack.
// Each scene is drawn from (age of the scene, now, seed) only; see screensaver.h.
#include "core/screensaver.h"

#include <stddef.h>

#include "core/log.h"
#include "core/ui/text.h"

static const char* TAG = "saver";

static const char* const NAMES[SAVER_COUNT] = {"AURORA", "PLASMA", "LAVA", "WARP", "RAIN", "MOIRE", "FIREFLIES"};

static const int8_t QSIN[65] = {0,   3,   6,   9,   12,  16,  19,  22,  25,  28,  31,  34,  37,  40,  43,  46,  49,
                                51,  54,  57,  60,  63,  65,  68,  71,  73,  76,  78,  81,  83,  85,  88,  90,  92,
                                94,  96,  98,  100, 102, 104, 106, 107, 109, 111, 112, 113, 115, 116, 117, 118, 120,
                                121, 122, 122, 123, 124, 125, 125, 126, 126, 126, 127, 127, 127, 127};

int saver_sin(uint32_t a) {
  a &= 255;
  if (a < 64) return QSIN[a];
  if (a < 128) return QSIN[128 - a];
  if (a < 192) return -QSIN[a - 128];
  return -QSIN[256 - a];
}

uint32_t saver_isqrt(uint32_t v) {
  uint32_t r = 0, bit = 1u << 30;
  while (bit > v) bit >>= 2;
  while (bit) {
    if (v >= r + bit) {
      v -= r + bit;
      r = (r >> 1) + bit;
    } else {
      r >>= 1;
    }
    bit >>= 2;
  }
  return r;
}

rgb_t saver_hue(uint8_t h, uint8_t v) {
  uint32_t region = h / 43u, rem = (uint32_t)(h - region * 43u) * 6u;  // 0..255 within the region
  uint8_t up = (uint8_t)(v * rem / 255u), down = (uint8_t)(v * (255u - rem) / 255u);
  switch (region) {
    case 0: return rgb(v, up, 0);
    case 1: return rgb(down, v, 0);
    case 2: return rgb(0, v, up);
    case 3: return rgb(0, down, v);
    case 4: return rgb(up, 0, v);
    default: return rgb(v, 0, down);
  }
}

static uint32_t hash32(uint32_t x) {  // small integer hash (deterministic "random" per index)
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

static inline uint8_t clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v; }

static inline void put(fb_t* fb, int x, int y, int r, int g, int b) {
  uint8_t* p = &fb->px[(y * FB_W + x) * 3];
  p[0] = clamp8(r);
  p[1] = clamp8(g);
  p[2] = clamp8(b);
}

static inline void add(fb_t* fb, int x, int y, int r, int g, int b) {
  if (x < 0 || y < 0 || x >= FB_W || y >= FB_H) return;
  uint8_t* p = &fb->px[(y * FB_W + x) * 3];
  p[0] = clamp8(p[0] + r);
  p[1] = clamp8(p[1] + g);
  p[2] = clamp8(p[2] + b);
}

// ---------------------------------------------------------------- scenes (t = ms into the scene, or the clock)

static void aurora(fb_t* fb, uint32_t t, uint32_t seed) {
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      int r = 0, g = 2 + y / 8, b = 10 + y / 4;  // night sky
      uint32_t h = hash32((uint32_t)(y * FB_W + x) ^ seed);
      if ((h & 63) == 0 && y < 20) {  // sparse stars, slow twinkle
        int tw = 40 + (saver_sin((h >> 8) + t / 60) + 127) / 4;
        r += tw, g += tw, b += tw;
      }
      put(fb, x, y, r, g, b);
    }
  for (int layer = 0; layer < 2; layer++) {
    int amp = layer ? 5 : 8, base = layer ? 18 : 13;
    for (int x = 0; x < FB_W; x++) {
      int wave = saver_sin((uint32_t)(x * 3) + t / (layer ? 55 : 40)) + saver_sin((uint32_t)(x * 7) - t / (layer ? 80 : 65));
      int yc = base + wave * amp / 254;
      int ray = 150 + (saver_sin((uint32_t)(x * 11) + t / 30 + (uint32_t)layer * 90) + 127) * 105 / 254;  // shimmer
      for (int y = 0; y < FB_H; y++) {
        int d = yc - y, i;
        if (d >= 0) i = 255 - d * (layer ? 30 : 20);  // rays fade upward
        else i = 255 + d * 110;                       // sharp lower edge
        if (i <= 0) continue;
        i = i * ray / 255;
        int up = d < 0 ? 0 : (d > 12 ? 12 : d);  // green at the edge → violet higher up
        int cr = layer ? 20 + up * 10 : 30 + up * 11, cg = layer ? 220 - up * 12 : 255 - up * 17, cb = layer ? 200 : 120 + up * 11;
        add(fb, x, y, cr * i / 255 / (layer ? 2 : 1), cg * i / 255 / (layer ? 2 : 1), cb * i / 255 / (layer ? 2 : 1));
      }
    }
  }
}

static void plasma(fb_t* fb, uint32_t t) {
  int cx = 32 + saver_sin(t / 50) * 20 / 127, cy = 16 + saver_sin(t / 70 + 40) * 10 / 127;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      int dx = x - cx, dy = y - cy;
      int v = saver_sin((uint32_t)(x * 8) + t / 12) + saver_sin((uint32_t)(y * 10) - t / 17) +
              saver_sin((uint32_t)((x + y) * 5) + t / 23) + saver_sin(saver_isqrt((uint32_t)(dx * dx + dy * dy)) * 12 - t / 9);
      rgb_t c = saver_hue((uint8_t)((v >> 2) + (int)(t / 20)), (uint8_t)(150 + (v + 508) * 90 / 1016));
      put(fb, x, y, c.r, c.g, c.b);
    }
}

static void lava(fb_t* fb, uint32_t t) {
  int bx[4], by[4];
  for (int i = 0; i < 4; i++) {
    bx[i] = 32 + saver_sin(t / (uint32_t)(90 + i * 17) + (uint32_t)i * 64) * 26 / 127;
    by[i] = 16 + saver_sin(t / (uint32_t)(110 + i * 23) + (uint32_t)i * 40) * 12 / 127;
  }
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      int f = 0;
      for (int i = 0; i < 4; i++) {
        int dx = x - bx[i], dy = (y - by[i]) * 2;  // squash vertically: blobs read rounder on the wide panel
        f += 49 * 256 / (dx * dx + dy * dy + 1);
      }
      int r = 18 + y / 2, g = 2, b = 30 - y / 2;  // deep purple glass
      if (f > 256) {                              // inside a blob: orange → yellow in the middle
        int k = f > 1024 ? 255 : (f - 256) / 3;
        r = 255, g = 80 + k * 140 / 255, b = 20 + k / 6;
      } else if (f > 150) {  // soft glow at the edge
        int k = (f - 150) * 255 / 106;
        r += k * 200 / 255, g += k * 40 / 255;
      }
      put(fb, x, y, r, g, b);
    }
}

static void warp(fb_t* fb, uint32_t t, uint32_t seed) {
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) put(fb, x, y, 0, 0, 6 + y / 6);
  const int Z = 1024;
  for (int i = 0; i < 48; i++) {
    uint32_t h = hash32((uint32_t)i * 2654435761u ^ seed);
    int sx0 = (int)(h & 255) - 128, sy0 = (int)((h >> 8) & 255) - 128;  // star direction
    if (!sx0 && !sy0) sx0 = 7;
    int z = Z - (int)((t / 6 + (h >> 16)) % (uint32_t)Z);  // comes towards you, slowly
    if (z < 16) continue;
    for (int k = 0; k < 2; k++) {  // the star and a short tail
      int zz = z + k * 24;
      int px = 32 + sx0 * 40 / zz, py = 16 + sy0 * 20 / zz;
      int br = (Z - zz) * 255 / Z;
      if (k) br /= 3;
      add(fb, px, py, br * 3 / 4, br * 4 / 5, br);
    }
  }
}

static void ripples(fb_t* fb, uint32_t t, uint32_t seed) {
  enum { N = 5 };
  int dx0[N], dy0[N], r4[N], amp[N];
  for (int i = 0; i < N; i++) {  // drop i: a new spot every period, from a hash of (seed, i, cycle)
    uint32_t period = 4200u + (uint32_t)i * 700u, tt = t + (uint32_t)i * 1300u, n = tt / period, local = tt % period;
    uint32_t h = hash32(seed ^ (uint32_t)i * 0x9e3779b9u ^ n * 0x85ebca6bu);
    dx0[i] = (int)(h % FB_W), dy0[i] = (int)((h >> 8) % FB_H);
    r4[i] = (int)(local / 15u);                         // radius in quarter pixels: ~16 px/s
    amp[i] = 255 - (int)(local * 255u / period);         // fades as it spreads
  }
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      int r = 0, g = 10 + saver_sin((uint32_t)(x * 4 + y * 6) + t / 40) / 32, b = 22 + y / 3;  // dark water
      for (int i = 0; i < N; i++) {
        int dx = x - dx0[i], dy = y - dy0[i];
        int d4 = (int)saver_isqrt((uint32_t)(dx * dx + dy * dy) * 16u);
        int diff = d4 > r4[i] ? d4 - r4[i] : r4[i] - d4;
        if (diff < 6) {
          int a = amp[i] * (6 - diff) / 6;
          r += a / 5, g += a * 3 / 5, b += a;
        }
      }
      put(fb, x, y, r, g, b);
    }
}

static void moire(fb_t* fb, uint32_t t) {
  int c1x = 32 + saver_sin(t / 37) * 24 / 127, c1y = 16 + saver_sin(t / 53 + 30) * 12 / 127;
  int c2x = 32 - saver_sin(t / 41 + 70) * 24 / 127, c2y = 16 - saver_sin(t / 47) * 12 / 127;
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      int ax = x - c1x, ay = y - c1y, bx = x - c2x, by = y - c2y;
      int d1 = (int)saver_isqrt((uint32_t)(ax * ax + ay * ay) * 4u), d2 = (int)saver_isqrt((uint32_t)(bx * bx + by * by) * 4u);
      int on = (((d1 + (int)(t / 60)) >> 3) ^ ((d2 - (int)(t / 80)) >> 3)) & 1;  // 4 px rings: readable on 64x32
      rgb_t c = saver_hue((uint8_t)((d1 + d2) + (int)(t / 30)), on ? 220 : 30);
      put(fb, x, y, c.r, c.g, c.b);
    }
}

static void fireflies(fb_t* fb, uint32_t t, uint32_t seed) {
  for (int y = 0; y < FB_H; y++)
    for (int x = 0; x < FB_W; x++) {
      int k = y * 255 / (FB_H - 1);  // dusk violet → dark green
      put(fb, x, y, 22 - k * 18 / 255, 6 + k * 14 / 255, 36 - k * 26 / 255);
    }
  for (int x = 0; x < FB_W; x++) {  // a soft line of grass at the bottom
    int hgt = 2 + (int)(hash32((uint32_t)x ^ seed) % 3u);
    for (int y = FB_H - hgt; y < FB_H; y++) put(fb, x, y, 2, 12, 6);
  }
  for (int i = 0; i < 14; i++) {
    uint32_t h = hash32(seed + (uint32_t)i * 7919u);
    uint32_t p = h & 255, q = (h >> 8) & 255;
    int x = 32 + (saver_sin(t / (uint32_t)(70 + i * 9) + p) * 28 + saver_sin(t / (uint32_t)(31 + i * 5) + q) * 4) / 127;
    int y = 14 + (saver_sin(t / (uint32_t)(90 + i * 11) + q) * 11 + saver_sin(t / (uint32_t)(23 + i * 3) + p) * 2) / 127;
    int glow = saver_sin(t / (uint32_t)(25 + i * 3) + (h >> 16));  // blink in and out
    if (glow <= 0) continue;
    int a = glow * 2;  // 0..254
    add(fb, x, y, a, a * 15 / 16, a * 3 / 8);
    add(fb, x - 1, y, a / 3, a / 3, a / 8);
    add(fb, x + 1, y, a / 3, a / 3, a / 8);
    add(fb, x, y - 1, a / 3, a / 3, a / 8);
    add(fb, x, y + 1, a / 3, a / 3, a / 8);
    add(fb, x - 1, y - 1, a / 8, a / 8, 0);
    add(fb, x + 1, y + 1, a / 8, a / 8, 0);
    add(fb, x - 1, y + 1, a / 8, a / 8, 0);
    add(fb, x + 1, y - 1, a / 8, a / 8, 0);
  }
}

// ---------------------------------------------------------------- state

const char* saver_scene_name(int scene) { return scene >= 0 && scene < SAVER_COUNT ? NAMES[scene] : "?"; }

void saver_reset(saver_t* s, uint32_t seed, uint32_t now) {
  s->seed = seed ? seed : 1;
  s->scene = (uint8_t)(hash32(s->seed) % SAVER_COUNT);
  s->hold = false;
  s->scene_from = now;
  s->label_until = 0;
  LOG_I(TAG, "start: %s", NAMES[s->scene]);
}

bool saver_tick(saver_t* s, uint32_t now) {
  if (s->hold || now - s->scene_from < SAVER_SCENE_MS) return false;
  s->scene = (uint8_t)((s->scene + 1) % SAVER_COUNT);
  s->scene_from = now;
  LOG_I(TAG, "next scene: %s", NAMES[s->scene]);
  return true;
}

void saver_next(saver_t* s, int dir, uint32_t now) {
  s->scene = (uint8_t)((s->scene + SAVER_COUNT + (dir < 0 ? -1 : 1)) % SAVER_COUNT);
  s->scene_from = now;
  s->label_until = now + SAVER_LABEL_MS;
  if (!s->label_until) s->label_until = 1;
  LOG_I(TAG, "scene %s (%s)", NAMES[s->scene], dir < 0 ? "previous" : "next");
}

void saver_toggle_hold(saver_t* s, uint32_t now) {
  s->hold = !s->hold;
  s->label_until = now + SAVER_LABEL_MS;
  if (!s->label_until) s->label_until = 1;
  if (!s->hold) s->scene_from = now;  // a full scene before the next change
  LOG_I(TAG, "%s %s", s->hold ? "holding" : "cycling from", NAMES[s->scene]);
}

void saver_render(const saver_t* s, fb_t* fb, uint32_t now, bool pending) {
  uint32_t age = now - s->scene_from;
  switch (s->scene) {
    case SAVER_AURORA: aurora(fb, age, s->seed); break;
    case SAVER_PLASMA: plasma(fb, age); break;
    case SAVER_LAVA: lava(fb, age); break;
    case SAVER_WARP: warp(fb, age, s->seed); break;
    case SAVER_RIPPLES: ripples(fb, age, s->seed); break;
    case SAVER_MOIRE: moire(fb, age); break;
    default: fireflies(fb, age, s->seed); break;
  }
  // fade in at the start of a scene, out at the end (only when cycling)
  uint32_t f = 256;
  if (age < SAVER_FADE_MS) f = age * 256u / SAVER_FADE_MS;
  if (!s->hold) {
    uint32_t left = age >= SAVER_SCENE_MS ? 0 : SAVER_SCENE_MS - age;
    if (left < SAVER_FADE_MS) {
      uint32_t g = left * 256u / SAVER_FADE_MS;
      if (g < f) f = g;
    }
  }
  if (f < 256)
    for (size_t i = 0; i < FB_BYTES; i++) fb->px[i] = (uint8_t)(fb->px[i] * f >> 8);
  if (s->label_until && (int32_t)(s->label_until - now) > 0) {  // the scene name after a manual change / hold
    char label[24];
    const char* name = NAMES[s->scene];
    int n = 0;
    for (; name[n] && n < 15; n++) label[n] = name[n];
    if (s->hold) {
      const char* h = " (HOLD)";
      for (int k = 0; h[k] && n < 23; k++) label[n++] = h[k];
    }
    label[n] = 0;
    fb_rect(fb, 0, 25, 64, 7, rgb(0, 0, 0));
    text_draw(fb, 1, 25, label, rgb(230, 230, 240));
  }
  if (pending) glyph_draw(fb, 59, 1, GLYPH_BANG, rgb(255, 60, 200));
}
