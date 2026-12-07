---
name: tidbyt-test
description: Run the Claude Tidbyt test suites — host unit tests (Unity, native), integration tests (pytest against the simulator), or on-device tests. Use when asked to test, run tests, or verify a change.
---
# Run tests

- Everything that runs on the Mac: `python3 tools/tb.py test` (unit + integration)
- Just unit: `python3 tools/tb.py test unit` → `pio test -e native`
- Just integration: `python3 tools/tb.py test integration` → `pytest test/integration`
- Integration params: `direct` (sim over HTTP, no token), `tether` (sim behind bridge.py over a pty, trusted), `wifi`
  (sim `--wifi --token`: untrusted link like device WiFi), and `device` when `TIDBYT_URL` is set.
- Real Tidbyt over WiFi: `TIDBYT_URL=http://claude-tidbyt.local python3 tools/tb.py test integration` (token from
  `$TIDBYT_TOKEN` / `.device-token`); over USB: start the bridge and use `TIDBYT_URL=http://127.0.0.1:8064`.
  `test_wifi.py::test_hook_latency` prints the hook round-trip.
- e2e with real Claude Code (spends a few haiku tokens): `python3 tools/tb.py test e2e` (`TIDBYT_URL` → device).
- On hardware (flashes a test image!): `python3 tools/tb.py test device`

Rules:
- New pure-logic code in `src/core/` needs a Unity test in `test/test_<module>/`.
- UI views need a golden-frame test (64×32 PPM in `test/golden/`). If a frame change is intentional, regenerate goldens with `UPDATE_GOLDEN=1` and show the user the before/after.
- Report counts (passed/failed) and the first failure verbatim. Never claim pass without having run it.
