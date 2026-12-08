// Spike S1 shared state + measurements. Writers: pad (BT thread), net, render.
// A single spinlock guards the pad snapshot; counters are plain 32-bit (atomic on Xtensa).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
  bool connected;
  char name[24];
  uint16_t buttons;
  uint8_t dpad;
  uint8_t misc;
  int16_t lx, ly, rx, ry;  // -512..511
  uint16_t l2, r2;         // 0..1023
  uint8_t battery;
  uint32_t reports;        // controller reports received (total)
  uint32_t edges;          // button-down edges (total)
  int64_t last_report_us;
  int64_t last_edge_us;    // esp_timer time of most recent button-down edge
} pad_snapshot_t;

typedef struct {
  // radio / network
  volatile bool wifi_up;
  volatile int8_t rssi;
  volatile uint32_t ip;     // network byte order, 0 = none
  volatile uint32_t http_requests;
  volatile int64_t last_http_us;
  // pad timing, windowed (reset by the stats logger every period)
  volatile uint32_t win_reports;
  volatile uint32_t win_max_gap_ms;
  volatile uint32_t report_hz;      // computed at end of last window
  volatile uint32_t max_gap_ms;     // max gap in last window
  // button -> pixels latency
  volatile uint32_t edge_to_frame_last_ms;
  volatile uint32_t edge_to_frame_max_ms;
  volatile uint32_t frames;
} metrics_t;

extern metrics_t g_metrics;

void pad_snapshot_get(pad_snapshot_t* out);
void pad_snapshot_update(const pad_snapshot_t* in);
void metrics_start_logger(int period_ms);
void metrics_log_heap(const char* where);
// Health snapshot as JSON (shared by HTTP /api/v1/health and the serial `health` command).
int metrics_health_json(char* buf, size_t len);
