"""End-to-end: a real headless Claude Code with http hooks → simulator → controller press → tool runs.

Opt-in (spends a few tokens):  python3 tools/tb.py test e2e
Set CLAUDE_BIN to override the claude executable; CLAUDE_E2E_MODEL to pick the model.
"""
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from tb import hooks_config  # noqa: E402

# Prefer the per-user install (what the `claude` shell alias points to) over whatever is first on PATH:
# on this Mac /usr/local/bin/claude is a stale global npm install that no longer runs.
_LOCAL = Path.home() / ".claude/local/claude"
CLAUDE = os.environ.get("CLAUDE_BIN") or (str(_LOCAL) if _LOCAL.exists() else shutil.which("claude") or "claude")
MODEL = os.environ.get("CLAUDE_E2E_MODEL", "claude-haiku-5-5")


@pytest.fixture
def workdir(tmp_path):
    return tmp_path


def run_claude(sim, workdir: Path, prompt: str, extra: tuple = ()) -> subprocess.Popen:
    settings = workdir / "settings.json"
    settings.write_text(json.dumps(hooks_config(sim.base, "e2e-mac", token=sim.token or False)))
    return subprocess.Popen(
        [CLAUDE, "-p", prompt, "--settings", str(settings), "--permission-mode", "default", "--model", MODEL,
         "--output-format", "json", *extra],
        cwd=workdir, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def wait_for_prompt(sim, proc, timeout=90):
    end = time.time() + timeout
    while time.time() < end and proc.poll() is None:
        p = sim.state()["pending"]
        if p:
            return p[0]
        time.sleep(0.25)
    raise AssertionError(f"no prompt parked (claude rc={proc.poll()}, stderr={proc.stderr.read() if proc.poll() is not None else ''})")


@pytest.mark.skipif(not Path(CLAUDE).exists() and not shutil.which(CLAUDE), reason="claude CLI not found")
def test_cross_allows_a_real_tool_call(sim, workdir):
    target = workdir / "touched.txt"
    proc = run_claude(sim, workdir, f"Use the Bash tool to run exactly: touch {target}  — then reply DONE.")
    prompt = wait_for_prompt(sim, proc)
    assert prompt["kind"] == "permission" and prompt["tool"] == "Bash" and "touch" in prompt["detail"]
    assert prompt["host"] == "e2e-mac"
    while proc.poll() is None:  # allow this and any follow-up prompts
        if sim.state()["pending"]:
            sim.press("cross")
        time.sleep(0.25)
    out = json.loads(proc.stdout.read())
    assert not out.get("is_error"), out
    assert target.exists()


@pytest.mark.skipif(not Path(CLAUDE).exists() and not shutil.which(CLAUDE), reason="claude CLI not found")
def test_triangle_denies_a_real_tool_call(sim, workdir):
    target = workdir / "never.txt"
    proc = run_claude(sim, workdir, f"Use the Bash tool to run exactly: touch {target}  — if it is denied, reply DENIED and stop.")
    wait_for_prompt(sim, proc)
    while proc.poll() is None:
        if sim.state()["pending"]:
            sim.press("triangle")
        time.sleep(0.25)
    out = json.loads(proc.stdout.read())
    assert not target.exists()
    assert out.get("permission_denials"), out


@pytest.mark.skipif(not Path(CLAUDE).exists() and not shutil.which(CLAUDE), reason="claude CLI not found")
def test_stop_screen_stops_claude(sim, workdir):
    """✕ on a working session → STOP CLAUDE? → ✕: its next hook answers continue:false → Claude stops (like Esc)."""
    a, b = workdir / "after1.txt", workdir / "after2.txt"
    proc = run_claude(sim, workdir,
                      f"Run these Bash commands as three SEPARATE tool calls, strictly one after another, never combined: "
                      f"`sleep 4`, then `touch {a}`, then `touch {b}`. Then reply DONE.",
                      extra=("--allowedTools", "Bash"))
    end = time.time() + 90
    pressed = False
    while time.time() < end and proc.poll() is None:
        sessions = sim.state()["sessions"]
        if not pressed and any(s["status"] == "tool" for s in sessions):  # the first tool is the sleep
            sim.press("ps")  # stopping lives in the session's submenu: PS → the session → STOP CLAUDE → ✕
            for _ in range(16):  # HOME opens on the focused session; make sure we're on a session row
                if sim.state().get("menu_row") == "session":
                    break
                sim.press("down")
            sim.press("cross")
            assert sim.state()["menu_path"][-1].startswith("session:")
            for _ in range(8):
                if sim.state().get("menu_row") == "stop":
                    break
                sim.press("down")
            sim.press("cross")
            assert sim.state()["view"] == "stop"
            sim.press("cross")
            pressed = True
            t_press = time.time()
        time.sleep(0.2)
    assert pressed, "never saw the sleep running"
    proc.wait(timeout=60)
    stopped_in = time.time() - t_press
    assert not a.exists() and not b.exists(), "Claude kept going after STOP"
    assert stopped_in < 30


@pytest.mark.skipif(not Path(CLAUDE).exists() and not shutil.which(CLAUDE), reason="claude CLI not found")
def test_circle_on_permission_is_back_and_prompt_waits(sim, workdir):
    """○ on a permission prompt only backs out: the prompt keeps waiting, ✕ reopens it, ✕ allows."""
    a = workdir / "first.txt"
    proc = run_claude(sim, workdir, f"Use the Bash tool to run exactly: touch {a} . Then reply DONE.")
    wait_for_prompt(sim, proc)
    sim.press("circle")
    time.sleep(1)
    st = sim.state()
    assert st["view"] == "home" and st["pending"], "○ answered the prompt"
    sim.press("cross")  # reopen
    sim.press("cross")  # YES
    proc.wait(timeout=90)
    assert a.exists()


@pytest.mark.skipif(not Path(CLAUDE).exists() and not shutil.which(CLAUDE), reason="claude CLI not found")
def test_quick_reply_makes_claude_continue(sim, workdir):
    """□ (wait for me) → Claude's Stop is held → ✕ on a quick reply → Claude continues with it → △ lets it finish."""
    proc = run_claude(sim, workdir, "Reply with just the word READY. Do not use any tools.",
                      extra=("--allowedTools", "Bash"))
    end = time.time() + 60
    while time.time() < end and not sim.state()["sessions"]:
        time.sleep(0.1)
    assert sim.state()["sessions"], "no session appeared"
    sim.press("square")  # wait for me when done
    stops = 0
    end = time.time() + 120
    while time.time() < end and proc.poll() is None:
        pend = sim.state()["pending"]
        if pend and pend[0]["kind"] == "stop":
            stops += 1
            if stops == 1:
                # Claude finished "READY": send a custom follow-up through the first quick reply
                sim.press("cross")  # KEEP GOING
            else:
                sim.press("triangle")  # that's all
        time.sleep(0.2)
    proc.wait(timeout=30)
    out = json.loads(proc.stdout.read())
    assert stops >= 2, f"Stop was held {stops} time(s); expected the continue to produce a second Stop"
    assert out.get("num_turns", 0) >= 1, out


@pytest.mark.skipif(not Path(CLAUDE).exists() and not shutil.which(CLAUDE), reason="claude CLI not found")
def test_edits_button_switches_session_to_accept_edits(sim, workdir):
    """EDITS on a Write prompt = Claude Code's own "accept edits" suggestion → the follow-up Edit isn't asked."""
    notes = workdir / "notes.txt"
    proc = run_claude(sim, workdir, f"Use the Write tool to create {notes} containing hello. "
                                    f"Then use the Edit tool to change hello to bye. Then reply DONE.")
    prompt = wait_for_prompt(sim, proc)
    assert prompt["tool"] == "Write"
    sim.press("right")  # focus EDITS (YES · EDITS · NO)
    sim.press("cross")
    prompts = 1
    while proc.poll() is None:
        p = sim.state()["pending"]
        if p:
            prompts += 1
            sim.press("triangle")
        time.sleep(0.25)
    assert prompts == 1, "the Edit asked again: accept-edits mode didn't take"
    assert notes.read_text().strip() == "bye"
    modes = {s.get("mode") for s in sim.state()["sessions"]}
    assert "acceptEdits" in modes or not sim.state()["sessions"], modes


@pytest.mark.skipif(not Path(CLAUDE).exists() and not shutil.which(CLAUDE), reason="claude CLI not found")
def test_focus_skill_sets_the_word(sim, workdir):
    """/tidbyt-focus tests → the skill finds the Tidbyt URL in the project's hooks and labels THIS session."""
    (workdir / ".claude" / "skills").mkdir(parents=True)
    shutil.copytree(ROOT / ".claude" / "skills" / "tidbyt-focus", workdir / ".claude" / "skills" / "tidbyt-focus")
    (workdir / ".claude" / "settings.local.json").write_text(json.dumps(hooks_config(sim.base, "e2e-mac", token=sim.token or False)))
    proc = subprocess.Popen([CLAUDE, "-p", "/tidbyt-focus tests", "--allowedTools", "Bash", "--model", MODEL,
                             "--output-format", "json"], cwd=workdir, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    seen = None  # watch while it runs: `claude -p` ends its session (SessionEnd) when it exits
    end = time.time() + 180
    while time.time() < end and proc.poll() is None and not seen:
        seen = next((s for s in sim.state()["sessions"] if s["focus"] == "TESTS"), None)
        time.sleep(0.1)
    out, err = proc.communicate(timeout=60)
    result = json.loads(out)
    assert seen, (result.get("result"), err[-500:])
    sid = result.get("session_id")
    if sid:  # the word landed on the session that ran the skill, not some other one
        assert seen["session_id"] == sid, (seen, sid)


@pytest.mark.skipif(not Path(CLAUDE).exists() and not shutil.which(CLAUDE), reason="claude CLI not found")
def test_mcp_server_set_focus(sim, workdir):
    """Real Claude Code talks to the Tidbyt's own MCP server (/mcp): lists the tools, calls set_focus, and the
    word lands on the session that made the call (found through its PreToolUse hook)."""
    headers = {"X-Tidbyt-Host": "e2e-mac", **({"X-Tidbyt-Token": sim.token} if sim.token else {})}
    cfg = workdir / "mcp.json"
    cfg.write_text(json.dumps({"mcpServers": {"tidbyt": {"type": "http", "url": sim.base + "/mcp", "headers": headers}}}))
    proc = run_claude(sim, workdir, "Use the tidbyt MCP server's set_focus tool to set the word to tests. Then reply DONE.",
                      extra=("--mcp-config", str(cfg), "--allowedTools", "mcp__tidbyt__set_focus,mcp__tidbyt__status"))
    seen = None
    end = time.time() + 120
    while time.time() < end and proc.poll() is None:
        for s in sim.state()["sessions"]:
            if s["focus"] == "TESTS":
                seen = s
        time.sleep(0.3)
    out, err = proc.communicate(timeout=60)
    assert seen, f"focus never set. claude rc={proc.returncode} out={out[-600:]} err={err[-600:]}"
    assert seen["host"] == "e2e-mac"
