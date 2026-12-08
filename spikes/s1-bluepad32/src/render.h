#pragma once
#include <stdint.h>
// 60fps task that visualises live pad state on the 64x32 HUB75 and measures button->frame latency.
int render_start(void);
// Copies the last rendered 64x32 RGB888 frame (6144 bytes) into out.
void render_copy_frame(uint8_t* out);
