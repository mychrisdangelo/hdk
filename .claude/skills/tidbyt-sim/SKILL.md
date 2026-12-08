---
name: tidbyt-sim
description: Run the Claude Tidbyt simulator on the Mac — same core (router, reducer, views) and HTTP API as the device; keyboard or HTTP as the controller. Use when asked to run the sim, preview the UI, demo it, or develop/test hooks without hardware.
---
# Simulator

Binary: `.pio/build/sim/program` (built by `tb.py sim`). Default `http://127.0.0.1:8064`.

**Headless (for Claude / tests)** — run in background:
`python3 tools/tb.py sim --port 8064 [--timeout-ms N] [--record DIR] [--token T]` → prints `sim ready http://…`
- See the screen: `python3 tools/tb.py screen --host 127.0.0.1:8064` → Read the PNG.
- State: `curl -s http://127.0.0.1:8064/api/v1/state | python3 -m json.tool`
- Press: `curl -s -XPOST http://127.0.0.1:8064/api/v1/input -d '{"button":"cross"}'` (`"hold":["r2"]` for always-allow). Buttons: up down left right cross circle square triangle l1 r1 l2 r2 l3 r3 create options ps.
- Fake events: `curl -XPOST …/hooks -H 'X-Tidbyt-Host: mac-a' --data @test/fixtures/pre_tool_use_bash.json` (`/hooks/decide` for permission/question → parks).
- `--record DIR` saves every real hook body → new fixtures (scrub personal paths before committing).

**Interactive (for the user)** — needs a real terminal, so tell the user to run it in a separate terminal window:
`python3 tools/tb.py sim --term` — 64×32 screen drawn with half-blocks; keys: arrows, x=✕ o=○ t=△ s=□ q/e=L1/R1 a=R2+✕ p=PS. Logs go to `logs/sim.log`.

**Drive it from real Claude Code** (another terminal):
`python3 tools/tb.py hooks --url http://127.0.0.1:8064 --host $(hostname -s) > /tmp/tidbyt-hooks.json && claude --settings /tmp/tidbyt-hooks.json`

Stop a background sim: `pkill -f '.pio/build/sim/program'`.
