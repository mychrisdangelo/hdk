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


def run_claude(sim, workdir: Path, prompt: str) -> subprocess.Popen:
    settings = workdir / "settings.json"
    settings.write_text(json.dumps(hooks_config(sim.base, "e2e-mac", token=False)))
    return subprocess.Popen(
        [CLAUDE, "-p", prompt, "--settings", str(settings), "--permission-mode", "default", "--model", MODEL,
         "--output-format", "json"],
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
