// Diagnostics → Controller: live visualisation of every DualSense input (born in spike S1).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "core/input.h"
#include "core/ui/fb.h"

typedef struct {
  bool wifi_up;
  bool http_active;    // a request was served in the last ~150ms
  uint32_t report_hz;  // controller reports/sec (bottom bar, 1px = 4Hz)
} diag_status_t;

// Pure: same inputs → same pixels. now_ms only drives the "scanning" blink.
void view_diag_pad(fb_t* fb, const pad_state_t* pad, const diag_status_t* st, uint32_t now_ms);
