// Run the core on a device-sized stack in the simulator (host only).
//
// The device runs every core entry point (router_handle, app_on_tick, app_render, …) on the shell task, whose stack
// is SHELL_STACK_BYTES (core/core.h). The Mac's main thread has 8 MB, so a path that overflows the device never
// shows up in the sim. With core_stack_start(n) every core call made through core_stack_run() executes on a worker
// thread whose usable stack is ~n bytes, with a PROT_NONE guard page directly under it: going past n bytes
// segfaults the sim (and prints "CORE STACK OVERFLOW") instead of silently scribbling. The stack is painted before
// use, so core_stack_stats() reports the high-water mark like FreeRTOS's uxTaskGetStackHighWaterMark().
//
// Host frames are not Xtensa frames: see planning.md §7b "Stack" for the calibration (tb.py stack vs this).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*core_job_fn)(void* arg);

// Start the worker with `bytes` of usable stack. 0 = disabled: core_stack_run() calls the job inline.
// Returns 0 on success (or when disabled), -1 on failure (logged; jobs then run inline).
int core_stack_start(size_t bytes);
// Run fn(arg) on the core stack and wait for it. Not re-entrant (a job may not submit a job; that runs inline).
void core_stack_run(core_job_fn fn, void* arg);

typedef struct {
  bool enabled;
  size_t size;      // requested usable bytes (SHELL_STACK_BYTES)
  size_t avail;     // bytes actually left for jobs below the worker's own frame (≈ size - ~100)
  size_t used_max;  // deepest point any job reached, measured from the worker frame (≈ device "used")
  size_t free_min;  // bytes never touched above the guard page (≈ device stack_free_shell)
  uint32_t jobs;
} core_stack_stats_t;
void core_stack_stats(core_stack_stats_t* out);  // call from inside a job or between jobs

// Self-test: a job that uses about `bytes` of stack (a recursion of 256-byte frames). For tests of the guard.
void core_stack_burn(size_t bytes);
