"""The controller as a remote for Claude Code, proven against a real *interactive* Claude Code (pseudo-terminal).

Each test starts the simulator (direct HTTP) and one interactive `claude` whose only hooks point at it
(`--settings`, `--setting-sources project,local`: this Mac's own Tidbyt hooks stay out), then plays the controller
through the simulator's HTTP API and checks what Claude actually did in its transcript.

Opt-in, spends a few cents of tokens:  CLAUDE_E2E=1 python3 -m pytest -q test/e2e   (or: python3 tools/tb.py test e2e)
Evidence per test in logs/e2e/: <name>.pty.log (terminal), .transcript.jsonl, .state.json, .sim.log.
"""
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / "test" / "integration"))
sys.path.insert(0, str(ROOT / "tools"))
import ptyclaude as pc  # noqa: E402
from simfixtures import SIM, Sim, _wait_line, free_port  # noqa: E402
from tb import hooks_config  # noqa: E402

pytestmark = [
    pytest.mark.skipif(os.environ.get("CLAUDE_E2E") != "1", reason="opt-in: CLAUDE_E2E=1 (spends tokens)"),
    pytest.mark.skipif(not (Path(pc.CLAUDE).exists() or shutil.which(pc.CLAUDE)), reason="claude CLI not found"),
]


@pytest.fixture
def rig(request, tmp_path):
    """(sim, claude-starter, workdir). The simulator on its own port; claude started by the test."""
    name = request.node.name
    pc.LOGS.mkdir(parents=True, exist_ok=True)
    log = open(pc.LOGS / f"{name}.sim.log", "w")
    port = free_port()
    sp = subprocess.Popen([str(SIM), "--port", str(port)], cwd=ROOT, stdout=subprocess.PIPE, stderr=log, text=True)
    _wait_line(sp, "sim ready")
    sim = Sim(port, None, sp)
    wd = tmp_path / "proj"
    wd.mkdir()
    started = []

    def start(permission_mode=None):
        c = pc.ClaudePty(name, wd, hooks_config(sim.base, "e2e-mac", token=False), permission_mode=permission_mode)
        started.append(c)
        c.start()
        return c

    yield sim, start, wd
    sid = sim.state()["sessions"][0]["session_id"] if sim.state()["sessions"] else ""
    pc.save_evidence(name, wd, sid, sim)
    for c in started:
        c.close()
    sp.terminate()
    sp.wait(timeout=5)
    log.close()


def wait(pred, timeout=120, step=0.3, what="condition"):
    end = time.time() + timeout
    while time.time() < end:
        v = pred()
        if v:
            return v
        time.sleep(step)
    raise AssertionError(f"timed out waiting for {what}")


def session(sim):
    ss = sim.state()["sessions"]
    return ss[0] if ss else None


def texts(wd, sim):
    return pc.assistant_texts(pc.transcript(wd, session(sim)["session_id"]))


def answer_prompts_until(sim, done, press="cross", timeout=120):
    end = time.time() + timeout
    while time.time() < end and not done():
        if sim.state()["pending"]:
            pc.log(f"parked {sim.state()['pending'][0]['tool']} → {press}")
            sim.press(press)
        time.sleep(0.3)
    assert done(), "never finished"


def test_done_next_reply_wakes_claude(rig):
    """Claude finishes → DONE · NEXT? on the Tidbyt → EXPLAIN → the asyncRewake Stop hook wakes Claude with it."""
    sim, start, wd = rig
    c = start()
    c.submit("Reply with just the word READY. Do not use any tools.")
    wait(lambda: (s := session(sim)) and s["status"] == "done", what="the first turn to end")
    time.sleep(1.0)  # the /hooks/next poll parks right after Stop
    sim.press("cross")  # home ✕ on a finished session → DONE · NEXT?
    assert sim.state()["view"] == "next"
    for _ in range(3):  # KEEP GOING → RUN THE TESTS → COMMIT IT → EXPLAIN
        sim.press("down")
    sim.press("cross")
    t = wait(lambda: len(texts(wd, sim)) >= 2 and texts(wd, sim), 90, what="Claude to answer again")
    assert t[0].strip().upper().startswith("READY")
    lines = pc.transcript(wd, session(sim)["session_id"])
    assert "The user replied from the Tidbyt: Briefly explain" in json.dumps(lines)  # what woke it


def test_multiple_choice_answered_on_the_tidbyt(rig):
    """AskUserQuestion → the question on the Tidbyt → ↓ ✕ picks Banana → Claude receives Banana."""
    sim, start, wd = rig
    c = start()
    c.submit("Use the AskUserQuestion tool to ask me one question: 'Which fruit?' with exactly three options: "
             "Apple, Banana, Cherry (single choice). After I answer, reply with only the fruit I picked, in capitals.")
    p = wait(lambda: (q := sim.state()["pending"]) and q[0], what="the question")
    assert p["kind"] == "question" and p["tool"] == "AskUserQuestion"
    sim.press("down")
    sim.press("cross")
    t = wait(lambda: any("BANANA" in x.upper() for x in texts(wd, sim)) and texts(wd, sim), 90, what="BANANA")
    results = pc.tool_results(pc.transcript(wd, session(sim)["session_id"]))
    assert any('"Which fruit?"="Banana"' in r for r in results), results


def test_plan_approved_on_the_tidbyt_runs_unchanged(rig):
    """Plan mode → ExitPlanMode on the Tidbyt → ✕ → Claude Code gets the plan back whole and carries it out."""
    sim, start, wd = rig
    target = wd / "plan_done.txt"
    c = start(permission_mode="plan")
    c.submit("Plan this tiny task, then present the plan for approval with ExitPlanMode right away (no research): "
             "create a file plan_done.txt in the current directory containing the single word ok. "
             "After approval, carry it out and reply DONE.")
    p = wait(lambda: (q := sim.state()["pending"]) and q[0], what="the plan")
    assert p["tool"] == "ExitPlanMode"
    sim.press("cross")
    answer_prompts_until(sim, target.exists)
    lines = pc.transcript(wd, session(sim)["session_id"])
    plan = next(u["input"]["plan"] for u in pc.tool_uses(lines) if u["name"] == "ExitPlanMode")
    approved = next(r for r in pc.tool_results(lines) if "approved your plan" in r)
    assert plan.splitlines()[0] in approved, "the plan Claude Code approved isn't the one Claude wrote"
    assert target.read_text().strip() == "ok"


def test_mode_picked_on_the_tidbyt_applies_at_the_next_step(rig):
    """MODE PLAN on the Tidbyt while the session is in auto/default: its next Read is made to ask, the Tidbyt
    answers allow + setMode at once, and plan mode is really on (it refuses the Write that follows)."""
    sim, start, wd = rig
    (wd / "notes.txt").write_text("hello\n")
    c = start(permission_mode="acceptEdits")  # a mode that would let the Write through
    c.submit("Reply with just OK. No tools.")
    wait(lambda: (s := session(sim)) and s["status"] == "done", what="the first turn")
    assert session(sim)["mode"] == "acceptEdits"
    pc.pick_mode(sim, "plan")
    assert session(sim)["mode_next"] == "plan"
    c.submit("Use the Read tool on notes.txt, then use the Write tool to create out.txt containing the word done. "
             "Then reply FINISHED.")
    wait(lambda: session(sim)["mode"] == "plan", what="the session to report plan mode")
    assert session(sim)["mode_next"] == ""
    answer_prompts_until(sim, lambda: session(sim)["status"] == "done", press="triangle")
    assert not (wd / "out.txt").exists(), "plan mode didn't take: the Write went through"
    assert sim.state()["pending"] == []


def test_say_reaches_claude_mid_task(rig):
    """A note queued on the Tidbyt while Claude works lands at its next tool step (PostToolUse additionalContext)."""
    sim, start, wd = rig
    c = start(permission_mode="acceptEdits")
    c.submit("Run these three Bash commands as three SEPARATE tool calls, strictly one after another: "
             "`sleep 4`, then `echo two`, then `echo three`. After each command, write one short sentence to me "
             "before the next one. Then reply DONE.")
    s = wait(lambda: (x := session(sim)) and x["status"] == "tool" and x, step=0.1, what="the first tool running")
    st, body = sim.request("POST", "/api/v1/say", json.dumps(
        {"session_id": s["session_id"], "text": "Say the word PINEAPPLE in your next message to me."}).encode())
    assert st == 200 and json.loads(body)["delivered"] is False
    answer_prompts_until(sim, lambda: session(sim)["status"] == "done")
    assert session(sim)["say"] == ""  # delivered once
    # What the Tidbyt controls: the note is in Claude's context right after the first tool's result, i.e. before
    # its second tool call (Claude Code records hook context in the transcript as an attachment / reminder).
    lines = pc.transcript(wd, session(sim)["session_id"])
    raw = [json.dumps(e) for e in lines]
    at = next((i for i, r in enumerate(raw) if "hook additional context: Message from the user" in r), None)
    assert at is not None, "the note never reached Claude's context"
    calls = [i for i, e in enumerate(lines) if e.get("type") == "assistant" and "tool_use" in raw[i]]
    assert len(calls) >= 2 and calls[0] < at < calls[1], (calls, at)
    # What the model does with it (usually obeys; a model may skip writing text altogether): reported, not failed.
    t = texts(wd, sim)
    if not any("PINEAPPLE" in x.upper() for x in t):
        import warnings
        warnings.warn(f"note delivered but the model didn't act on it this run: {t}")


def test_say_to_a_finished_session_is_its_next_prompt(rig):
    """SAY when Claude is done: the held NEXT? poll carries it and Claude wakes."""
    sim, start, wd = rig
    c = start()
    c.submit("Reply with just the word READY. Do not use any tools.")
    wait(lambda: (s := session(sim)) and s["status"] == "done", what="the first turn")
    time.sleep(1.0)
    st, body = sim.request("POST", "/api/v1/say", json.dumps(
        {"session_id": session(sim)["session_id"], "text": "Now reply with just the word MANGO."}).encode())
    assert st == 200 and json.loads(body)["delivered"] is True
    wait(lambda: any("MANGO" in x.upper() for x in texts(wd, sim)), 90, what="MANGO")
