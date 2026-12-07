"""tools/tb.py and the hooks it writes: silent `curl … || true` command hooks (nothing installed on the Mac),
shell-safe quoting, the token never shown, connect/disconnect idempotent with backups, and — over every link —
the generated commands really reach the Tidbyt, and stay silent when it's off."""
import json
import os
import shlex
import subprocess
import sys

from simfixtures import FIXTURES, ROOT, SIM, _wait_line, free_port
from test_sim_contract import in_thread

sys.path.insert(0, str(ROOT / "tools"))
from tb import _is_tidbyt_hook, hook_target, hooks_config  # noqa: E402

EVENTS = {"SessionStart", "UserPromptSubmit", "Notification", "SubagentStart", "SubagentStop", "PreToolUse",
          "PostToolUse", "PostToolUseFailure", "PermissionRequest", "Stop", "SessionEnd"}
DECIDE = {("PreToolUse", "AskUserQuestion"), ("PermissionRequest", "*"), ("Stop", None)}


def hooks_of(cfg):
    for ev, groups in cfg["hooks"].items():
        for g in groups:
            for h in g["hooks"]:
                yield ev, g.get("matcher"), h


def run_hook(h: dict, fixture: str, timeout: float = 20) -> subprocess.CompletedProcess:
    """Run a command hook the way Claude Code does: through a shell, hook JSON on stdin."""
    return subprocess.run(["/bin/sh", "-c", h["command"]], input=(FIXTURES / f"{fixture}.json").read_bytes(),
                          capture_output=True, timeout=timeout)


def run_tb(*args, env_extra=None):
    env = {**os.environ, **(env_extra or {})}
    return subprocess.run([sys.executable, str(ROOT / "tools" / "tb.py"), *args], cwd=ROOT, env=env,
                          capture_output=True, text=True, timeout=60)


def test_every_hook_is_a_silent_curl_that_never_fails():
    host = "Chris's Mac; rm -rf ~ $(whoami)"  # hostile label: must arrive as one literal header
    cfg = hooks_config("http://claude-tidbyt.local/", host, "0123abcd")
    assert set(cfg["hooks"]) == EVENTS
    seen_decide = set()
    for ev, matcher, h in hooks_of(cfg):
        cmd = h["command"]
        assert h["type"] == "command" and cmd.startswith("curl -sf ") and cmd.endswith(" || true"), cmd
        argv = shlex.split(cmd[: -len(" || true")])
        assert f"X-Tidbyt-Host: {host}" in argv and "X-Tidbyt-Token: 0123abcd" in argv
        assert argv[argv.index("--data-binary") + 1] == "@-"  # the hook JSON from stdin, untouched
        url = argv[-1]
        assert url.startswith("http://claude-tidbyt.local/hooks")  # no double slash from the trailing /
        curl_timeout = int(argv[argv.index("-m") + 1])
        assert h["timeout"] > curl_timeout  # curl gives up first, so Claude Code never reports a hook timeout
        if url.endswith("/hooks/decide"):
            seen_decide.add((ev, matcher))
            assert curl_timeout == 300  # held until a button press (the device answers {} first, at 240 s)
        else:
            assert curl_timeout <= 5  # status: fire and forget
        assert _is_tidbyt_hook(h)
    assert seen_decide == DECIDE
    pr = cfg["hooks"]["PermissionRequest"][0]["hooks"][0]
    assert hook_target(pr) == ("http://claude-tidbyt.local", "0123abcd")


def test_token_modes():
    env = hooks_config("http://127.0.0.1:8064", "m", True)["hooks"]["Stop"][0]["hooks"][0]["command"]
    assert '"X-Tidbyt-Token: $TIDBYT_TOKEN"' in env  # expanded by the shell at run time; the value is never written
    none = hooks_config("http://127.0.0.1:8064", "m", False)["hooks"]["Stop"][0]["hooks"][0]["command"]
    assert "X-Tidbyt-Token" not in none and _is_tidbyt_hook({"command": none})
    assert not _is_tidbyt_hook({"type": "command", "command": "curl -sf http://example.com"})
    assert hook_target({"type": "command", "command": "echo hi"}) is None


def test_generated_hooks_reach_the_tidbyt(sim):
    """The exact commands tb.py writes, run through /bin/sh, against every link (WiFi: literal token)."""
    cfg = hooks_config(sim.base, "mac-hook", sim.token or False)
    pre = cfg["hooks"]["PreToolUse"][0]["hooks"][0]
    r = run_hook(pre, "pre_tool_use_bash")
    assert r.returncode == 0 and json.loads(r.stdout) == {} and r.stderr == b""
    s = sim.state()["sessions"]
    assert len(s) == 1 and s[0]["host"] == "mac-hook" and s[0]["status"] == "tool"
    stop = cfg["hooks"]["Stop"][0]["hooks"][0]
    assert json.loads(run_hook(stop, "stop").stdout) == {}  # Stop: answered at once unless □ is on
    perm = cfg["hooks"]["PermissionRequest"][0]["hooks"][0]
    t = in_thread(run_hook, perm, "permission_request_bash")
    sim.wait_pending(1)
    sim.press("cross")
    r = t.result(timeout=20)
    assert r.returncode == 0
    assert json.loads(r.stdout)["hookSpecificOutput"]["decision"]["behavior"] == "allow"
    end = cfg["hooks"]["SessionEnd"][0]["hooks"][0]
    assert run_hook(end, "session_end").returncode == 0
    assert sim.state()["sessions"] == []


def test_hooks_are_silent_when_the_tidbyt_is_off_or_refuses():
    dead = hooks_config(f"http://127.0.0.1:{free_port()}", "m", False)  # nothing listening
    for _, _, h in hooks_of(dead):
        r = run_hook(h, "permission_request_bash", timeout=10)
        assert (r.returncode, r.stdout, r.stderr) == (0, b"", b""), h["command"]
    port = free_port()
    p = subprocess.Popen([str(SIM), "--port", str(port), "--wifi", "--token", "right"], cwd=ROOT,
                         stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    try:
        _wait_line(p, "sim ready")
        wrong = hooks_config(f"http://127.0.0.1:{port}", "m", "wrong")  # 401 → curl -f prints nothing
        r = run_hook(wrong["hooks"]["PermissionRequest"][0]["hooks"][0], "permission_request_bash")
        assert (r.returncode, r.stdout, r.stderr) == (0, b"", b"")
    finally:
        p.terminate()
        p.wait(timeout=5)


def tidbyt_hook_count(path):
    cfg = json.loads(path.read_text())
    return sum(1 for _, _, h in hooks_of(cfg) if _is_tidbyt_hook(h))


def test_connect_and_disconnect_are_idempotent_and_keep_your_settings(tmp_path):
    settings = tmp_path / ".claude" / "settings.local.json"
    settings.parent.mkdir()
    mine = {"permissions": {"allow": ["Bash(ls)"]}, "hooks": {"Stop": [{"hooks": [{"type": "command", "command": "echo mine"}]}]}}
    settings.write_text(json.dumps(mine, indent=2) + "\n")
    base = ["--dir", str(tmp_path), "--host", "mac-test"]

    dry = run_tb("connect", *base)
    assert dry.returncode == 0 and "Not written" in dry.stdout
    assert json.loads(settings.read_text()) == mine  # dry run: untouched

    assert run_tb("connect", *base, "--yes").returncode == 0
    n = tidbyt_hook_count(settings)
    assert n == 12
    cfg = json.loads(settings.read_text())
    assert cfg["permissions"] == mine["permissions"]
    assert any(h["command"] == "echo mine" for _, _, h in hooks_of(cfg))  # yours kept
    assert json.loads((settings.parent / "settings.local.json.bak-tidbyt").read_text()) == mine  # backup first

    again = run_tb("connect", *base, "--yes")
    assert again.returncode == 0 and "no change" in again.stdout and tidbyt_hook_count(settings) == n

    moved = run_tb("connect", *base, "--url", "http://127.0.0.1:9999", "--yes")  # re-point: replaced, not added
    assert moved.returncode == 0 and tidbyt_hook_count(settings) == n
    assert "127.0.0.1:8064" not in settings.read_text() and "127.0.0.1:9999" in settings.read_text()

    where = run_tb("where", "--dir", str(tmp_path))
    assert "CONNECTED" in where.stdout and "(12 hooks)" in where.stdout

    assert run_tb("disconnect", "--dir", str(tmp_path), "--yes").returncode == 0
    assert json.loads(settings.read_text()) == mine  # exactly what you had
    again = run_tb("disconnect", "--dir", str(tmp_path), "--yes")
    assert again.returncode == 0 and "no Tidbyt hooks" in again.stdout


def test_connect_with_env_token_never_writes_or_prints_its_value(tmp_path):
    secret = "env-secret-value-42"
    r = run_tb("connect", "--dir", str(tmp_path), "--token", "--yes", env_extra={"TIDBYT_TOKEN": secret})
    assert r.returncode == 0 and secret not in r.stdout + r.stderr
    text = (tmp_path / ".claude" / "settings.local.json").read_text()
    assert "$TIDBYT_TOKEN" in text and secret not in text


def test_disconnect_and_where_cope_with_missing_or_broken_files(tmp_path):
    r = run_tb("disconnect", "--dir", str(tmp_path), "--yes")
    assert r.returncode == 0 and "nothing connected" in r.stdout
    broken = tmp_path / ".claude" / "settings.local.json"
    broken.parent.mkdir()
    broken.write_text("{ not json")
    r = run_tb("where", "--dir", str(tmp_path))
    assert r.returncode == 0 and "Traceback" not in r.stderr
    r = run_tb("connect", "--dir", str(tmp_path), "--yes")  # refuses rather than overwrite what it can't read
    assert r.returncode != 0
    assert broken.read_text() == "{ not json"
