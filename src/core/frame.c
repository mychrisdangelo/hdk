#include "core/frame.h"

#include <string.h>

#include "core/log.h"
#include "core/ui/text.h"

static const char* TAG = "frame";

_Static_assert(TICKER_STEP_MS % FRAME_MS == 0, "a ticker pixel step must last a whole number of frames");
_Static_assert(TICKER_PAUSE_MS % FRAME_MS == 0, "the ticker pause must end on a frame");

static uint32_t grid_floor(uint32_t t) { return t - t % FRAME_MS; }

void frame_pacer_init(frame_pacer_t* p, uint32_t now) {
  *p = (frame_pacer_t){.next = grid_floor(now) + FRAME_MS};
  LOG_I(TAG, "pacer: %d ms frames on an absolute grid (ticker step %d ms = %d frames)", FRAME_MS, TICKER_STEP_MS,
        TICKER_STEP_MS / FRAME_MS);
}

uint32_t frame_pacer_wait_ms(const frame_pacer_t* p, uint32_t now) {
  int32_t d = (int32_t)(p->next - now);
  return d > 0 ? (uint32_t)d : 0;
}

bool frame_pacer_due(frame_pacer_t* p, uint32_t now, uint32_t* frame_t) {
  if ((int32_t)(now - p->next) < 0) return false;
  uint32_t slot = grid_floor(now);  // latest grid slot that has started (== p->next when on time)
  if ((int32_t)(slot - p->next) > 0) {
    uint32_t missed = (slot - p->next) / FRAME_MS;
    p->skipped += missed;
    LOG_D(TAG, "late by %u ms: skipped %u frame(s)", (unsigned)(now - p->next), (unsigned)missed);
  }
  *frame_t = slot;
  p->next = slot + FRAME_MS;
  p->frames++;
  return true;
}

void frame_dedupe_reset(frame_dedupe_t* d) { d->valid = false; }

bool frame_dedupe_changed(frame_dedupe_t* d, const fb_t* fb) {
  if (d->valid && !memcmp(d->last.px, fb->px, FB_BYTES)) {
    d->unchanged++;
    return false;
  }
  memcpy(d->last.px, fb->px, FB_BYTES);
  d->valid = true;
  d->pushed++;
  return true;
}
