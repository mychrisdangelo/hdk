// SCREENSAVER: small procedural animations for the 64x32 panel (no images, no per-frame allocation).
// Every scene is a pure function of the clock (and a seed): render(state, now) draws the same frame for the same
// inputs, so goldens are exact and nothing has to run while the screen is hidden.
// Scenes cycle every SAVER_SCENE_MS with a short fade through black; ✕ / → next, ← previous, △ hold this scene.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/ui/fb.h"

typedef enum {
  SAVER_AURORA,     // soothing: green / violet curtains over faint stars
  SAVER_PLASMA,     // trippy: four interfering sine fields, cycling hues
  SAVER_LAVA,       // soothing: warm metaballs drifting
  SAVER_WARP,       // calm drift through a starfield
  SAVER_RIPPLES,    // soothing: raindrops on dark water
  SAVER_MOIRE,      // trippy: two moving ring sets, XOR'd
  SAVER_FIREFLIES,  // soothing: glowing dots wandering over a dusk gradient
  SAVER_COUNT
} saver_scene_t;

#define SAVER_SCENE_MS 30000u  // each scene, when cycling
#define SAVER_FADE_MS 1200u    // fade out / in at a scene change
#define SAVER_LABEL_MS 2500u   // the scene name shows this long after a manual change

typedef struct {
  uint8_t scene;        // current scene (saver_scene_t)
  bool hold;            // △: stay on this scene
  uint32_t scene_from;  // when the current scene started (ms)
  uint32_t label_until; // show the scene name until (0 = not)
  uint32_t seed;        // varies ripples / fireflies per open
} saver_t;

void saver_reset(saver_t* s, uint32_t seed, uint32_t now);
// Advance the scene when its time is up (unless held). Returns true when the scene changed.
bool saver_tick(saver_t* s, uint32_t now);
void saver_next(saver_t* s, int dir, uint32_t now);  // dir +1 / -1, shows the name
void saver_toggle_hold(saver_t* s, uint32_t now);
const char* saver_scene_name(int scene);
void saver_render(const saver_t* s, fb_t* fb, uint32_t now, bool pending);

// helpers (exposed for tests)
int saver_sin(uint32_t a);  // a: 256 = full turn → -127..127
uint32_t saver_isqrt(uint32_t v);
rgb_t saver_hue(uint8_t h, uint8_t v);  // full saturation hue wheel at brightness v
