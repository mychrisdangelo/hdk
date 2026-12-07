// THE CORE'S CONTRACT with a shell (device: platform/esp32/shell.c · host: host/sim_main.c · tests: test/harness.h).
//
// The core (src/core, pure C, no ESP-IDF) is one state machine, app_t, owned by ONE task (device: the "shell" task,
// core 1, 10 KB stack; sim: its single poll loop). Nothing else may read or write app_t: other tasks (httpd, USB
// tether rx, BTstack, timers) post events to that task's queue, and the shell calls the entry points below. Entry
// points never block, never do I/O and are not re-entrant; their only outputs are the screen (app_render) and the
// effects list (core/fx.h), which the shell executes in order afterwards and then frees.
//
// EVENTS IN (call from the owning task only)
//   requests      router_handle(app, http_req_t, now, fx)          core/router.h   any transport; replies may come
//                                                                                    later (parked prompts)
//   hang-ups      app_on_request_closed(app, req_id, now, fx)      a parked request's client went away
//   presses       app_on_pad_press(app, kind, raw, raw_held, now, fx)  a controller (by position; mapped to roles)
//                 app_on_press(app, role, held, now, fx)           API / tests (already a role)
//   time          app_on_tick(app, now, fx)                        every loop (device: ≥ 40/s): deadlines, games,
//                                                                    overlays; then app_render(app, fb, frame_time)
//   web answers   app_answer_permission(app, seq, allow, now, fx)  (via router → core/web.c)
//   shell state   app_set_pad · app_set_network · app_set_setup · app_set_scan       no effects; logged on change
//   boot          app_init → (rng, token, transport) → pair_load (NVS computers) → app_set_face_layout (NVS) →
//                 app_set_pad → app_boot_window                    see docs/architecture.html "init order"
//
// EFFECTS OUT: core/fx.h (replies, pad feedback, WiFi ops, BT pair/forget, NVS saves).
//
// Time is a uint32_t ms that wraps every 49.7 days: compare with signed differences (app_time_reached).
#pragma once
#include "core/app.h"
#include "core/fx.h"
#include "core/pairing.h"
#include "core/router.h"

// The owning task's stack, in bytes. Device: the shell task (platform/esp32/shell.c). The simulator runs every core
// call on a stack exactly this big with a guard page under it (src/host/core_stack.c), so a path that would overflow
// the device crashes the sim in tests too; `python3 tools/tb.py stack` estimates the device's worst static path.
// 8 KB overflowed on hooks (router + log printf); watch stack_free_shell in /api/v1/health.
#define SHELL_STACK_BYTES 12288  // 2026-12-07: +2 KB after About + a game + web pairing + back button (static estimate 9328 B, over the 9216 budget at 10240)
