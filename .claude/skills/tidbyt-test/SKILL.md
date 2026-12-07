---
name: tidbyt-test
description: Run the Claude Tidbyt test suites — host unit tests (Unity, native), integration tests (pytest against the simulator), or on-device tests. Use when asked to test, run tests, or verify a change.
---
# Run tests

- Everything that runs on the Mac: `python3 tools/tb.py test` (unit + integration)
- Just unit (+ golden frames): `pio test -e native` (≈5 s). One suite: `pio test -e native -f test_router`.
  - `test/test_app` reducer + screens (button grammar, prompts, quick replies, focus, apps, timers, goldens)
  - `test/test_router` HTTP API: auth per link, bad input, status page, WiFi setup endpoints; `test/test_web` browser pages
  - `test/test_snake`, `test/test_hooks` (parser + reply JSON), `test_tether`, `test_jsontrim`, `test_diag_pad`
  - shared driver for app/router: `test/harness.h` (`post`, `hook`, `press`, `reply_for`, `render_golden`, …)
- Just integration: `python3 -m pytest -q test/integration` (≈15 s; builds the sim first)
  - params: `direct` (sim over HTTP, no token), `tether` (sim behind bridge.py over a pty, trusted), `wifi`
    (sim `--wifi --token`: untrusted link like device WiFi), and `device` when `TIDBYT_URL` is set.
  - `test_api_edges.py` (focus, malformed input, full prompt table, hostile names), `test_stack.py` (core stack),
    `test_stackcheck.py` (`tb.py stack` rules), `test_smoke.py` (`tb.py smoke` vs sim + a fake device), `test_tb_hooks.py`
    (the `curl … || true` hooks tb.py writes, connect/disconnect), `test_repoint.py`, `test_wifi*.py`, …
- Stack (the device-only crash class; see planning §7b "Stack"):
  - The sim runs every core call on a **device-sized stack** (`SHELL_STACK_BYTES` = 10240, `core/core.h`) with a guard
    page: an overflow kills the sim with `CORE STACK OVERFLOW` in `logs/sim-test-*.log`, so the test that triggered it
    fails. On by default (sim `--core-stack 0` turns it off). `/api/v1/health` → `device.stack_free_shell`,
    `stack_used_shell_max`. `test_stack.py` runs a hostile workload and asserts ≥ 2 KB free (host numbers).
  - `python3 tools/tb.py stack` — static worst path of the shell task from the last device build (ELF `entry` frames
    + GCC `.ci` call graph): per-entry table, full worst path, top branches; exit 1 over budget (10240 − 1 KB).
    `--host` adds the host-vs-xtensa frame calibration. `tb.py build` runs it as a warning (`build --strict` fails).
    Report in `logs/stack-report.txt`. Report the deepest new path when a change adds depth.
- Post-flash soak (hardware: only when the user asks, never while another session uses the device):
  `python3 tools/tb.py smoke --url http://claude-tidbyt.local --seconds 120` (or `--url http://127.0.0.1:8064` via the
  bridge). Fails on reboot (uptime going back), frames stalled, `stack_free_shell` < 1024 / heap < 12000, or the device
  going silent; JSON report in `logs/smoke-*.json`. Works against the sim too (`test_smoke.py` covers it).
- Real Tidbyt over WiFi: `TIDBYT_URL=http://claude-tidbyt.local python3 tools/tb.py test integration` (token from
  `$TIDBYT_TOKEN` / `.device-token`); over USB: start the bridge and use `TIDBYT_URL=http://127.0.0.1:8064`.
  `test_wifi.py::test_hook_latency` prints the hook round-trip. Only when no other session is using the device.
- e2e with real Claude Code (spends API calls): run only what you changed, `python3 -m pytest -q test/e2e -k <name>`
  (`TIDBYT_URL` → device).
- On hardware (flashes a test image!): `python3 tools/tb.py test device` — ask first.

Rules:
- Every new feature lands with unit tests in `src/core` tests (failure paths too: malformed / oversized input, full
  tables, unknown buttons, timers across the 2^32 ms wrap, hostile strings in HTML/JSON), plus an integration test
  if it crosses HTTP. A bug fix lands with a regression test that fails without it.
- UI views need a golden frame (64×32 PPM in `test/golden/`). If a frame change is intentional, regenerate with
  `UPDATE_GOLDEN=1 pio test -e native`, look at it (`python3 tools/tb.py png --scale 8 test/golden/<name>.ppm` →
  `logs/<name>.png`) and show the user the before/after.
- The effect list holds 16 effects per call: tests that loop over many requests call `fx_free(&fx)` between them.
- Report counts (passed/failed) and the first failure verbatim. Never claim pass without having run it.
