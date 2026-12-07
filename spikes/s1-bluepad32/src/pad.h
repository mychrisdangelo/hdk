#pragma once
struct uni_platform;
// Bluepad32 "custom platform": receives DualSense events on the BTstack thread.
struct uni_platform* pad_get_platform(void);
