# Claude Tidbyt (fork of tidbyt/hdk)

Building a 10-foot Claude Code console on a Tidbyt **Gen1** (ESP32-D0WD-V3, 8MB flash, 8MB PSRAM) driven by a PS5 DualSense.

- Start every session by reading `planning.md` (goals, decisions, current phase, log).
- Architecture: `docs/architecture.html`. Overview + quiz: `docs/presentation.html`. Keep all three in sync (skill `tidbyt-docs`).
- All build/flash/monitor/ip/test/sim work goes through `python3 tools/tb.py …` (wrapped by the `tidbyt-*` skills). Default env is `tidbyt` (Gen1), not `tidbyt-gen2`.
- `src/core/` must stay pure C (no ESP-IDF includes) so it runs in unit tests and the simulator; hardware code lives in `src/platform/esp32/`.
- Log generously with per-module tags, for both success and failure paths.
- Never commit `.env`, `backups/` (flash images contain device WiFi creds/keys) or `logs/`.
- Before flashing, a backup must exist in `backups/`. Restoring overwrites the whole flash, so confirm with the user first.
