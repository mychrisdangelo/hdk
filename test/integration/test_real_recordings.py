"""Replay hook payloads recorded from real Claude Code (sim --record) through the simulator."""
import json
from pathlib import Path

from simfixtures import FIXTURES
from test_sim_contract import in_thread

REAL = sorted((FIXTURES / "real").glob("*/"))


def replay(sim, folder: Path):
    seen = []
    for f in sorted(folder.glob("*.json")):
        body = f.read_bytes()
        decide = f.stem.endswith("-decide")
        if not decide:
            status, data = sim.request("POST", "/hooks", body, host="recorded")
            assert status == 200 and json.loads(data) == {}, f.name
        else:
            t = in_thread(sim.request, "POST", "/hooks/decide", body, host="recorded")
            sim.wait_pending(1)
            seen.append(sim.state()["pending"][0])
            sim.press("cross")
            status, data = t.result()
            assert status == 200, f.name
            out = json.loads(data)["hookSpecificOutput"]
            assert out.get("decision", {}).get("behavior") == "allow" or out.get("permissionDecision") == "allow"
    return seen


def test_real_recordings_replay_cleanly(sim):
    assert REAL, "no recordings in test/fixtures/real"
    for folder in REAL:
        prompts = replay(sim, folder)
        assert prompts, f"{folder.name}: expected at least one decision"
        assert prompts[0]["tool"] == "Bash"
    assert sim.state()["sessions"] == []  # SessionEnd removed it
