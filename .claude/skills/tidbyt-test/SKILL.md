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
  - `test_api_edges.py` (focus, malformed input, full prompt table, hostile names), `test_tb_hooks.py`
    (the `curl … || true` hooks tb.py writes, connect/disconnect), `test_repoint.py`, `test_wifi*.py`, …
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
