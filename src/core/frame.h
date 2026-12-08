// Frame pacing + change detection for the 64x32 screen. Pure C; the device shell and the simulator both use it.
//
// Why: scrolling text moves one pixel every TICKER_STEP_MS. If frames are rendered at arbitrary wall-clock times
// (e.g. every 33 ms with scheduling jitter), a pixel step lands on alternating 1- and 2-frame gaps — visible
// judder ("sluggish" scrolling). So:
//   * frames sit on an absolute FRAME_MS grid and are rendered *at their grid time*, not at "whenever the loop
//     woke up" — late wake-ups don't shift the animation phase;
//   * TICKER_STEP_MS is a whole number of frames, so every pixel step lasts exactly the same number of frames;
//   * a frame identical to the last one shown is not pushed to the panel (the HUB75 push + buffer flip is the
//     most expensive thing the render loop does; most frames of a mostly-static screen are identical).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/ui/fb.h"

#define FRAME_MS 25  // 40 fps grid; TICKER_STEP_MS (text.h) must be a multiple of it

typedef struct {
  uint32_t next;      // grid time of the next frame
  uint32_t frames;    // frames rendered
  uint32_t skipped;   // grid slots missed because the loop ran late by a whole frame or more
} frame_pacer_t;

void frame_pacer_init(frame_pacer_t* p, uint32_t now);
// ms until the next frame is due (0 = due now). Use as the event-wait timeout.
uint32_t frame_pacer_wait_ms(const frame_pacer_t* p, uint32_t now);
// True when a frame is due at `now`; *frame_t is the grid time to render with (<= now). A loop that fell more than
// one frame behind renders the latest grid slot once (no burst of catch-up frames) and counts the missed ones.
bool frame_pacer_due(frame_pacer_t* p, uint32_t now, uint32_t* frame_t);

typedef struct {
  fb_t last;      // what the panel shows now
  bool valid;
  uint32_t pushed, unchanged;
} frame_dedupe_t;

void frame_dedupe_reset(frame_dedupe_t* d);  // next frame is pushed whatever it holds (e.g. panel was cleared)
// True (and remembers it) when fb differs from the last frame pushed; false = skip the push.
bool frame_dedupe_changed(frame_dedupe_t* d, const fb_t* fb);
