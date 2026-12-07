---
name: tidbyt-test
description: Run the Claude Tidbyt test suites — host unit tests (Unity, native), integration tests (pytest against the simulator), or on-device tests. Use when asked to test, run tests, or verify a change.
---
# Run tests

- Everything that runs on the Mac: `python3 tools/tb.py test` (unit + integration)
- Just unit: `python3 tools/tb.py test unit` → `pio test -e native`
- Just integration: `python3 tools/tb.py test integration` → `pytest test/integration`
- On hardware (flashes a test image!): `python3 tools/tb.py test device`

Rules:
- New pure-logic code in `src/core/` needs a Unity test in `test/test_<module>/`.
- UI views need a golden-frame test (64×32 PPM in `test/golden/`). If a frame change is intentional, regenerate goldens with `UPDATE_GOLDEN=1` and show the user the before/after.
- Report counts (passed/failed) and the first failure verbatim. Never claim pass without having run it.
