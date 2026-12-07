---
name: tidbyt-sim
description: Run the Claude Tidbyt simulator on the Mac — same core UI + HTTP API as the device, rendering the 64x32 screen in the terminal/browser, keyboard as controller. Use when asked to run the sim, preview the UI, or try things without hardware.
---
# Simulator

1. Start in background: `python3 tools/tb.py sim` (run_in_background). It listens on `http://127.0.0.1:8064` and logs `sim ready`.
2. Screen: `curl -s http://127.0.0.1:8064/api/v1/screen.png -o /tmp/s.png` then Read the PNG to see it; or open `http://127.0.0.1:8064/` in a browser for a live view.
3. Controller input: `curl -s -XPOST http://127.0.0.1:8064/api/v1/input -d '{"button":"cross"}'` (buttons: up down left right cross circle square triangle l1 r1 options ps).
4. Fake Claude events: `curl -XPOST http://127.0.0.1:8064/hooks -H 'content-type: application/json' -d @test/fixtures/permission_request.json`.

If the sim isn't built yet, `tb.py sim` says so — it's a Phase 1 deliverable in planning.md.
