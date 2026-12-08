#include "display.h"

#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static const char *TAG = "display";


#ifdef TIDBYT_GEN2
#define R1 5
#define G1 23
#define BL1 4
#define R2 2
#define G2 22
#define BL2 32

#define CH_A 25
#define CH_B 21
#define CH_C 26
#define CH_D 19
#define CH_E -1  // assign to pin 14 if using more than two panels

#define LAT 18
#define OE 27
#define CLK 15
#else
#define R1 21
#define G1 2
#define BL1 22
#define R2 23
#define G2 4
#define BL2 27

#define CH_A 26
#define CH_B 5
#define CH_C 25
#define CH_D 18
#define CH_E -1  // assign to pin 14 if using more than two panels

#define LAT 19
#define OE 32
#define CLK 33
#endif

static display_stats_t s_stats;  // render task only (display_stats is called from the same task)
static MatrixPanel_I2S_DMA *_matrix;  // NULL until display_initialize() succeeds

int display_initialize() {
  // Initialize the panel.
  HUB75_I2S_CFG::i2s_pins pins = {R1,   G1,   BL1,  R2,   G2,  BL2, CH_A,
                                  CH_B, CH_C, CH_D, CH_E, LAT, OE,  CLK};

#ifdef TIDBYT_GEN2
  bool invert_clock_phase = false;
#else
  bool invert_clock_phase = true;
#endif

  HUB75_I2S_CFG mxconfig(64,                      // width
                         32,                      // height
                         1,                       // chain length
                         pins,                    // pin mapping
                         HUB75_I2S_CFG::FM6126A,  // driver chip
                         true,                    // double-buffering
                         HUB75_I2S_CFG::HZ_10M,   // clock speed
                         1,                       // latch blanking
                         invert_clock_phase       // invert clock phase
  );

  MatrixPanel_I2S_DMA *m = new MatrixPanel_I2S_DMA(mxconfig);
  size_t dma_before = heap_caps_get_free_size(MALLOC_CAP_DMA);

  // Set brightness and clear the screen.
  m->setBrightness8(DISPLAY_DEFAULT_BRIGHTNESS);
  if (!m->begin()) {
    ESP_LOGE(TAG, "HUB75 begin() failed (DMA memory?)");
    return 1;
  }
  _matrix = m;
  s_stats.dma_bytes = (uint32_t)(dma_before - heap_caps_get_free_size(MALLOC_CAP_DMA));  // the panel's share
  ESP_LOGI(TAG, "HUB75 DMA buffers: %u bytes of internal RAM (%d-bit colour, double-buffered)",
           (unsigned)s_stats.dma_bytes, PIXEL_COLOR_DEPTH_BITS);
  _matrix->fillScreenRGB888(0, 0, 0);
  ESP_LOGI(TAG, "HUB75 64x32 up: panel refresh %d Hz, double-buffered", _matrix->calculated_refresh_rate);

  return 0;
}

void display_shutdown() {
  display_clear();
  _matrix->stopDMAoutput();
}

void display_draw(const uint8_t *pix, int width, int height,
		  int channels, int ixR, int ixG, int ixB) {
  for (unsigned int i = 0; i < height; i++) {
    for (unsigned int j = 0; j < width; j++) {
      const uint8_t *p = &pix[(i * width + j) * channels];
      uint8_t r = p[ixR];
      uint8_t g = p[ixG];
      uint8_t b = p[ixB];

      _matrix->drawPixelRGB888(j, i, r, g, b);
    }
  }
  _matrix->flipDMABuffer();
}

void display_clear() { _matrix->fillScreenRGB888(0, 0, 0); }

// ---------------------------------------------------------------- flip without spinning
// MatrixPanel_I2S_DMA::flipDMABuffer() (inline, in the library header) waits for the panel scan to wrap *twice*
// with `while (!i2s_parallel_is_previous_buffer_free()) {}` — a busy loop of 1.5 refresh periods on average
// (~10 ms at ~150 Hz) per frame, burning the render core. The linker wraps that poll (src/CMakeLists.txt:
// -Wl,--wrap=i2s_parallel_is_previous_buffer_free) so each "not yet" sleeps one tick instead: same flip timing
// (to within 1 ms, far inside one scan period), the CPU is free for HTTP and the app meanwhile.
extern "C" bool __real_i2s_parallel_is_previous_buffer_free();
extern "C" bool __wrap_i2s_parallel_is_previous_buffer_free() {
  if (__real_i2s_parallel_is_previous_buffer_free()) return true;
  vTaskDelay(1);
  return __real_i2s_parallel_is_previous_buffer_free();
}

// ---------------------------------------------------------------- timed push
// Panel wiring: which source channel (0 r, 1 g, 2 b) each wire gets. Some Gen1 panels are wired differently.
static volatile uint8_t s_ord[3] = {0, 1, 2};

void display_set_order(const char *order) {  // "rgb", "brg", ...
  uint8_t o[3];
  for (int i = 0; i < 3; i++) {
    char c = order && order[i] ? order[i] : "rgb"[i];
    o[i] = c == 'r' ? 0 : c == 'g' ? 1 : 2;
  }
  for (int i = 0; i < 3; i++) s_ord[i] = o[i];
  ESP_LOGI(TAG, "colour order: %c%c%c", "rgb"[o[0]], "rgb"[o[1]], "rgb"[o[2]]);
}

// Colour gains (SETTINGS → colour balance): one table per source colour, identity until a gain is set.
static uint8_t s_gain_lut[3][256];
static bool s_gains_on;  // false: every gain is 100 % (skip the tables)
static int s_oe = -1;    // the brightness last set (OE time), -1 = the driver's default

void display_set_brightness(int oe) {
  if (oe < 1) oe = 1;  // never fully off: SCREEN OFF is a black frame, not zero brightness
  if (oe > 64) oe = 64;
  if (oe == s_oe) return;
  s_oe = oe;
  if (!_matrix) {
    ESP_LOGW(TAG, "brightness %d/64 noted (display not running)", oe);
    return;
  }
  int64_t t0 = esp_timer_get_time();
  _matrix->setPanelBrightness(oe);  // rewrites the OE bits of both DMA buffers (no pixel data touched)
  ESP_LOGI(TAG, "brightness %d/64 (set in %lld us)", oe, (long long)(esp_timer_get_time() - t0));
}

void display_set_gains(uint8_t r_pct, uint8_t g_pct, uint8_t b_pct) {
  const uint8_t g[3] = {r_pct, g_pct, b_pct};
  bool on = false;
  for (int c = 0; c < 3; c++) {
    unsigned pct = g[c] > 100 ? 100 : g[c];
    if (pct != 100) on = true;
    for (int v = 0; v < 256; v++) s_gain_lut[c][v] = (uint8_t)((v * pct + 50) / 100);
  }
  s_gains_on = on;
  ESP_LOGI(TAG, "colour gains r %u%% g %u%% b %u%%%s", (unsigned)g[0], (unsigned)g[1], (unsigned)g[2],
           on ? "" : " (as drawn)");
}

void display_push(const uint8_t *rgb) {
  if (!_matrix) return;  // headless (display failed to start): the API still works
  int64_t t0 = esp_timer_get_time();
  if (s_gains_on) {
    for (int y = 0; y < 32; y++)
      for (int x = 0; x < 64; x++) {
        const uint8_t *p = &rgb[(y * 64 + x) * 3];
        const uint8_t c[3] = {s_gain_lut[0][p[0]], s_gain_lut[1][p[1]], s_gain_lut[2][p[2]]};
        _matrix->drawPixelRGB888(x, y, c[s_ord[0]], c[s_ord[1]], c[s_ord[2]]);
      }
  } else {
    for (int y = 0; y < 32; y++)
      for (int x = 0; x < 64; x++) {
        const uint8_t *p = &rgb[(y * 64 + x) * 3];
        _matrix->drawPixelRGB888(x, y, p[s_ord[0]], p[s_ord[1]], p[s_ord[2]]);
      }
  }
  int64_t t1 = esp_timer_get_time();
  _matrix->flipDMABuffer();
  int64_t t2 = esp_timer_get_time();
  s_stats.pushed++;
  s_stats.refresh_hz = (uint32_t)_matrix->calculated_refresh_rate;
  if ((uint32_t)(t1 - t0) > s_stats.draw_us_max) s_stats.draw_us_max = (uint32_t)(t1 - t0);
  if ((uint32_t)(t2 - t1) > s_stats.flip_us_max) s_stats.flip_us_max = (uint32_t)(t2 - t1);
  s_stats.flip_us_total += (uint32_t)(t2 - t1);
}

uint32_t display_flip_us_total(void) { return s_stats.flip_us_total; }

void display_stats(display_stats_t *out) {
  *out = s_stats;
  s_stats.draw_us_max = 0;
  s_stats.flip_us_max = 0;
}
