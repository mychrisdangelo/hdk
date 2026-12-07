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
from tb import ENRICH_EVENTS, ENRICH_SH, SAY_EVENTS, SAY_SH, _is_tidbyt_hook, hook_target, hooks_config  # noqa: E402

EVENTS = {"SessionStart", "UserPromptSubmit", "Notification", "SubagentStart", "SubagentStop", "PreToolUse",
          "PostToolUse", "PostToolUseFailure", "PermissionRequest", "Stop", "SessionEnd", "StopFailure",
          "PermissionDenied"}
N_HOOKS = 15  # one per event, + PreToolUse(AskUserQuestion) on /hooks/decide, + Stop's asyncRewake NEXT? poll
DECIDE = {("PreToolUse", "AskUserQuestion"), ("PermissionRequest", "*")}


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
    seen_decide, seen_next = set(), []
    for ev, matcher, h in hooks_of(cfg):
        cmd = h["command"]
        if h.get("asyncRewake"):  # DONE · NEXT?: r=$(curl … /hooks/next) && … exit 2; exit 0
            seen_next.append(ev)
            assert cmd.startswith("r=$(curl -sf ") and cmd.endswith("; exit 0"), cmd
            argv = shlex.split(cmd[len("r=$("): cmd.index(") && ")])
            assert argv[-1] == "http://claude-tidbyt.local/hooks/next" and f"X-Tidbyt-Host: {host}" in argv
            assert argv[argv.index("--connect-timeout") + 1] == "1"  # Tidbyt off: gives up at once, silent
            assert h["timeout"] > int(argv[argv.index("-m") + 1]) >= 3600
            continue
        if ev in ENRICH_EVENTS:  # branch + AI title spliced into the JSON, then the same curl
            assert cmd.startswith(ENRICH_SH), cmd
            cmd = cmd[len(ENRICH_SH):]
        if ev in SAY_EVENTS and matcher == "*":  # what Claude last said, spliced in, then the same curl
            assert cmd.startswith(SAY_SH), cmd
            cmd = cmd[len(SAY_SH):]
        assert h["type"] == "command" and cmd.startswith("curl -sf ") and cmd.endswith(" || true"), cmd
        argv = shlex.split(cmd[: -len(" || true")])
        assert f"X-Tidbyt-Host: {host}" in argv and "X-Tidbyt-Token: 0123abcd" in argv
        assert argv[argv.index("--data-binary") + 1] == "@-"  # the hook JSON from stdin, untouched
        url = argv[-1]
        assert url.startswith("http://claude-tidbyt.local/hooks")  # no double slash from the trailing /
        curl_timeout = int(argv[argv.index("-m") + 1])
        connect_timeout = int(argv[argv.index("--connect-timeout") + 1])
        assert h["timeout"] > curl_timeout  # curl gives up first, so Claude Code never reports a hook timeout
        if url.endswith("/hooks/decide"):
            seen_decide.add((ev, matcher))
            assert curl_timeout == 300  # held until a button press (the device answers {} first, at 240 s)
            assert connect_timeout == 3
            assert h["statusMessage"] == "Waiting on the Tidbyt\u2026"  # the terminal says why Claude paused
        else:
            assert curl_timeout <= 5  # status: fire and forget
            assert connect_timeout == 1  # an unreachable Tidbyt costs <= 1 s per status hook
            assert "statusMessage" not in h
        assert _is_tidbyt_hook(h)
    assert seen_decide == DECIDE
    assert seen_next == ["Stop"]
    assert [h.get("asyncRewake", False) for h in cfg["hooks"]["Stop"][0]["hooks"]] == [False, True]  # status first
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
    assert json.loads(run_hook(stop, "stop").stdout) == {}  # Stop: always answered at once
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


def test_connect_py_and_tb_py_write_the_same_hooks():
    """web/connect.py (served by the Tidbyt) and tools/tb.py must never drift apart."""
    sys.path.insert(0, str(ROOT / "web"))
    import connect  # noqa: E402
    for base, host, tok in [("http://claude-tidbyt.local", "mac a", "0123abcd"), ("http://10.0.0.7/", "m'b", "t")]:
        assert connect.hooks_config(base.rstrip("/"), host, tok) == hooks_config(base, host, tok)["hooks"]
    assert connect.STATUS_EVENTS == __import__("tb").STATUS_EVENTS
    assert connect.TOOL_STATUS_EVENTS == __import__("tb").TOOL_STATUS_EVENTS
    assert connect.ENRICH_SH == ENRICH_SH and connect.ENRICH_EVENTS == ENRICH_EVENTS
    assert connect.SAY_SH == SAY_SH and connect.SAY_EVENTS == SAY_EVENTS


def _enrich_env(tmp_path, head="ref: refs/heads/feat/session-tag\n", git_file=False):
    """A project with a .git (or a worktree's .git file) and a transcript holding Claude Code's ai-title lines."""
    proj = tmp_path / "proj"
    (proj / "src").mkdir(parents=True)
    gd = tmp_path / "gitdir" if git_file else proj / ".git"
    gd.mkdir()
    (gd / "HEAD").write_text(head)
    if git_file:
        (proj / ".git").write_text("gitdir: ../gitdir\n")
    tr = tmp_path / "t.jsonl"
    tr.write_text('{"type":"ai-title","aiTitle":"First title","sessionId":"s"}\n{"type":"user","x":"' + "y" * 1000
                  + '"}\n{"type":"ai-title","aiTitle":"Fix the scroll | stutter & \\"hitch\\"","sessionId":"s"}\n')
    return {**os.environ, "CLAUDE_PROJECT_DIR": str(proj / "src")}, tr


def _run_enriched(h, payload: dict, env) -> subprocess.CompletedProcess:
    return subprocess.run(["/bin/sh", "-c", h["command"]], input=json.dumps(payload, indent=2).encode(),
                          capture_output=True, timeout=20, env=env)


def test_enriched_hooks_send_branch_and_ai_title(sim, tmp_path):
    """SessionStart / UserPromptSubmit, the exact commands tb.py writes, through /bin/sh over every link: the Tidbyt
    learns the branch (from .git/HEAD, walking up from a subfolder) and Claude Code's latest AI title, cleaned."""
    cfg = hooks_config(sim.base, "mac-tag", sim.token or False)["hooks"]
    env, tr = _enrich_env(tmp_path)
    p = {"session_id": "s-enrich", "transcript_path": str(tr), "cwd": str(tmp_path / "proj"),
         "hook_event_name": "SessionStart", "source": "startup"}
    r = _run_enriched(cfg["SessionStart"][0]["hooks"][0], p, env)
    assert r.returncode == 0 and r.stderr == b"", r.stderr
    s = sim.state()["sessions"][0]
    assert s["branch"] == "feat/session-tag" and s["project"] == "proj"
    assert s["title"] == "Fix the scroll stutter hitch"[: len(s["title"])] and s["title"].startswith("Fix the scroll")
    assert str(tmp_path / "proj").startswith(s["cwd"]) and len(s["cwd"]) > 20  # kept up to 95 bytes
    # no repo, no transcript: still posts; the device keeps what it knew
    p.update(hook_event_name="UserPromptSubmit", prompt="go", transcript_path="/nonexistent")
    r = _run_enriched(cfg["UserPromptSubmit"][0]["hooks"][0], p, {**os.environ, "CLAUDE_PROJECT_DIR": "/"})
    assert r.returncode == 0
    s = sim.state()["sessions"][0]
    assert s["status"] == "thinking" and s["branch"] == "feat/session-tag" and s["title"].startswith("Fix the")


def test_enrich_reads_a_worktree_git_file_and_survives_a_hostile_branch(tmp_path):
    """No Tidbyt needed: the fragment alone (what curl would POST) for a worktree and a branch full of quote marks."""
    env, tr = _enrich_env(tmp_path, head='ref: refs/heads/x"y|z$(id)\n', git_file=True)
    r = subprocess.run(["/bin/sh", "-c", ENRICH_SH[: -len(" | ")]], capture_output=True, timeout=10, env=env,
                       input=json.dumps({"session_id": "s", "transcript_path": str(tr)}).encode())
    body = json.loads(r.stdout)  # still valid JSON
    assert body["tidbyt_branch"] == "xyzid" and body["session_id"] == "s"
    r = subprocess.run(["/bin/sh", "-c", ENRICH_SH[: -len(" | ")]], capture_output=True, timeout=10, env=env,
                       input=b"not json")
    assert r.stdout == b"not json"  # doesn't start with "{": untouched


def _say_transcript(tmp_path, last: str):
    """A transcript like Claude Code's: an old assistant text, a tool result quoting "role":"assistant", a subagent's
    text (sidechain), then `last` (JSON-escaped as Claude Code writes it), then the tool call it narrates."""
    lines = [
        {"type": "assistant", "isSidechain": False, "message": {"role": "assistant", "content": [{"type": "text", "text": "old words"}]}},
        {"type": "user", "message": {"role": "user", "content": [{"type": "tool_result", "content": [{"type": "text", "text": 'x "role":"assistant" y'}]}]}},
        {"type": "assistant", "isSidechain": True, "message": {"role": "assistant", "content": [{"type": "text", "text": "a subagent"}]}},
        {"type": "assistant", "isSidechain": False, "message": {"role": "assistant", "content": [{"type": "text", "text": last}]}},
        {"type": "assistant", "isSidechain": False, "message": {"role": "assistant", "content": [{"type": "tool_use", "id": "t", "name": "Bash", "input": {"command": "ls"}}]}},
    ]
    tr = tmp_path / "say.jsonl"
    tr.write_text("".join(json.dumps(x, separators=(",", ":"), ensure_ascii=False) + "\n" for x in lines))
    return tr


def test_say_fragment_sends_claudes_latest_words_and_survives_hostile_text(tmp_path):
    """No Tidbyt needed: the PreToolUse fragment alone. Quotes, backslashes, sed's & and |, $(…), newlines and UTF-8
    all arrive as one valid JSON string; a subagent's text and quoted tool output are never picked."""
    last = 'Merging A & B | C — it\'s "done" in path\\to\\x\n$(id) `rm -rf ~` ⏺ **bold**'
    tr = _say_transcript(tmp_path, last)
    r = subprocess.run(["/bin/sh", "-c", SAY_SH[: -len(" | ")]], capture_output=True, timeout=10,
                       input=json.dumps({"session_id": "s", "transcript_path": str(tr)}, indent=2).encode())
    assert r.returncode == 0 and r.stderr == b"", r.stderr
    body = json.loads(r.stdout)
    assert body["session_id"] == "s"
    assert body["tidbyt_say"] == "Merging A & B | C — it's 'done' in path/to/x $(id) `rm -rf ~` ⏺ **bold**"
    long = "word " * 200
    r = subprocess.run(["/bin/sh", "-c", SAY_SH[: -len(" | ")]], capture_output=True, timeout=10,
                       input=json.dumps({"transcript_path": str(_say_transcript(tmp_path, long))}).encode())
    assert 250 <= len(json.loads(r.stdout)["tidbyt_say"].encode()) <= 300  # bounded
    for tp in ("/nonexistent", ""):  # no transcript: "" and the hook still posts
        r = subprocess.run(["/bin/sh", "-c", SAY_SH[: -len(" | ")]], capture_output=True, timeout=10,
                           input=json.dumps({"session_id": "s", "transcript_path": tp}).encode())
        assert json.loads(r.stdout)["tidbyt_say"] == ""


def test_read_view_shows_claudes_narration_from_the_generated_hook(sim, tmp_path):
    """The exact PreToolUse command tb.py writes, over every link: the Tidbyt learns what Claude said between tool
    calls (cleaned for its font), your prompt replaces it, last turn's words don't come back, △ opens READ, ○ leaves."""
    cfg = hooks_config(sim.base, "mac-say", sim.token or False)["hooks"]
    pre = cfg["PreToolUse"][0]["hooks"][0]
    tr = _say_transcript(tmp_path, "Merging the reset-button branch; combining both sides — three small overlaps.")
    p = {"session_id": "s-say", "transcript_path": str(tr), "cwd": str(tmp_path), "hook_event_name": "PreToolUse",
         "tool_name": "Bash", "tool_input": {"command": "git merge feat/x", "description": "Merge"}}
    r = _run_enriched(pre, p, dict(os.environ))
    assert r.returncode == 0, r.stderr
    s = sim.state()["sessions"][0]
    assert s["said_by"] == "claude"
    assert s["said"] == "Merging the reset-button branch; combining both sides - three small overlaps."
    # your next prompt is kept beside it; Claude's old words stay until it says something new
    up = dict(p, hook_event_name="UserPromptSubmit", prompt="run the tests please")
    up.pop("tool_name"), up.pop("tool_input")
    _run_enriched(cfg["UserPromptSubmit"][0]["hooks"][0], up, dict(os.environ))
    s = sim.state()["sessions"][0]
    assert s["you"] == "run the tests please"
    assert s["said"] == "Merging the reset-button branch; combining both sides - three small overlaps."
    said_s = s["said_s"]
    _run_enriched(pre, p, dict(os.environ))  # the transcript's last text is still the old one: nothing changes
    s = sim.state()["sessions"][0]
    assert s["said"].startswith("Merging") and s["said_s"] >= said_s
    tr.write_text(tr.read_text() + json.dumps({"type": "assistant", "isSidechain": False, "message": {
        "role": "assistant", "content": [{"type": "text", "text": "Running the tests now."}]}},
        separators=(",", ":")) + "\n")  # compact, as Claude Code writes its transcript
    _run_enriched(pre, p, dict(os.environ))
    s = sim.state()["sessions"][0]
    assert (s["you"], s["said"], s["said_by"]) == ("run the tests please", "Running the tests now.", "claude")
    # △ = READ, ↑ faster, ○ back
    sim.press("triangle")
    st = sim.state()
    assert st["read_mode"] is True and st["view"] == "home"
    sim.press("up")
    assert sim.state()["read_speed"] == 2
    sim.press("circle")
    assert sim.state()["read_mode"] is False and sim.state()["view"] == "home"


def test_new_events_through_the_generated_hooks(sim):
    """StopFailure, PostToolUseFailure, subagents, a terminal-only prompt and an ExitPlanMode approval, sent by
    the exact curl commands tb.py writes, over every link (USB: through the bridge's trimming)."""
    cfg = hooks_config(sim.base, "mac-new", sim.token or False)["hooks"]
    first = lambda ev, i=0: cfg[ev][i]["hooks"][0]  # noqa: E731
    assert run_hook(first("UserPromptSubmit"), "user_prompt_submit").returncode == 0
    run_hook(first("StopFailure"), "stop_failure_rate_limit")
    s = sim.state()["sessions"][0]
    assert (s["status"], s["error"], s["detail"]) == ("idle", "RATE LIMIT", "API Error: Rate limit reached")
    run_hook(first("PostToolUseFailure"), "post_tool_use_failure_bash")
    assert sim.state()["sessions"][0]["detail"] == "Bash failed: Exit code 1"
    run_hook(first("PermissionDenied"), "permission_denied_auto")
    assert sim.state()["sessions"][0]["detail"].startswith("auto mode denied Bash")
    run_hook(first("SubagentStart"), "subagent_start_explore")
    run_hook(first("SubagentStop"), "subagent_stop_internal")  # internal agent: doesn't count down
    assert sim.state()["sessions"][0]["subagents"] == 1
    run_hook(first("SubagentStop"), "subagent_stop_explore")
    assert sim.state()["sessions"][0]["subagents"] == 0
    run_hook(first("Notification"), "notification_permission")
    s = sim.state()["sessions"][0]
    assert s["status"] == "needs_you" and s["needs_terminal"] is True
    run_hook(first("Stop"), "stop_background")
    s = sim.state()["sessions"][0]
    assert s["bg_tasks"] == 2 and [b["label"] for b in s["bg"]] == ["tail logs", "Review the diff"]
    # ExitPlanMode: ✕ approves, and the answer carries the whole plan back (else Claude Code ignores the allow)
    t = in_thread(run_hook, first("PermissionRequest"), "permission_request_exit_plan")
    sim.wait_pending(1)
    sim.press("cross")
    r = t.result(timeout=30)
    d = json.loads(r.stdout)["hookSpecificOutput"]["decision"]
    sent = json.loads((FIXTURES / "permission_request_exit_plan.json").read_text())["tool_input"]
    assert d["behavior"] == "allow" and d["updatedInput"] == sent


def run_next(h: dict, fixture: str = "stop", timeout: float = 30) -> subprocess.CompletedProcess:
    """The asyncRewake one-liner, run through /bin/sh like Claude Code does (stdin = the Stop JSON)."""
    return subprocess.run(["/bin/sh", "-c", h["command"]], input=(FIXTURES / f"{fixture}.json").read_bytes(),
                          capture_output=True, timeout=timeout)


def wait_next(sim, want=True, timeout=10):
    import time
    end = time.time() + timeout
    while time.time() < end:
        s = sim.state()["sessions"]
        if s and s[0].get("next") == want:
            return
        time.sleep(0.05)
    raise AssertionError(f"session next != {want}: {sim.state()['sessions']}")


def test_next_poll_wakes_claude_with_the_picked_reply(sim):
    """Pick RUN THE TESTS on the Tidbyt → the one-liner prints the reply on stderr and exits 2 (asyncRewake)."""
    cfg = hooks_config(sim.base, "mac-next", sim.token or False)["hooks"]
    status, nxt = cfg["Stop"][0]["hooks"]
    assert run_hook(status, "stop").returncode == 0
    t = in_thread(run_next, nxt)
    wait_next(sim)
    assert sim.state()["view"] == "home"  # nothing jumps onto the screen
    sim.press("cross")  # ✕ on the finished session: DONE · NEXT?
    assert sim.state()["view"] == "next"
    sim.press("down")  # RUN THE TESTS
    sim.press("cross")
    r = t.result(timeout=30)
    assert r.returncode == 2, (r.returncode, r.stdout, r.stderr)
    assert r.stderr.decode().strip() == "The user replied from the Tidbyt: Run the tests and fix anything that fails."
    assert r.stdout == b""
    s = sim.state()["sessions"][0]
    assert s["status"] == "thinking" and s["next"] is False


def test_next_poll_exits_0_when_you_type_in_the_terminal_or_pick_thats_all(sim):
    cfg = hooks_config(sim.base, "mac-next", sim.token or False)["hooks"]
    nxt = cfg["Stop"][0]["hooks"][1]
    t = in_thread(run_next, nxt)
    wait_next(sim)
    run_hook(cfg["UserPromptSubmit"][0]["hooks"][0], "user_prompt_submit")  # typed in the terminal
    r = t.result(timeout=30)
    assert (r.returncode, r.stdout, r.stderr) == (0, b"", b"")
    t = in_thread(run_next, nxt)
    wait_next(sim)
    sim.press("cross")
    sim.press("triangle")  # THAT'S ALL
    r = t.result(timeout=30)
    assert (r.returncode, r.stdout, r.stderr) == (0, b"", b"")
    t1 = in_thread(run_next, nxt)
    wait_next(sim)
    t2 = in_thread(run_next, nxt)  # a newer Stop for the same session replaces the older poll
    r = t1.result(timeout=30)
    assert (r.returncode, r.stderr) == (0, b"")
    run_hook(cfg["SessionEnd"][0]["hooks"][0], "session_end")  # session over: the newer one goes too
    r = t2.result(timeout=30)
    assert (r.returncode, r.stderr) == (0, b"")


def test_next_poll_is_silent_and_fast_when_the_tidbyt_is_unreachable():
    import time
    for base in [f"http://127.0.0.1:{free_port()}", "http://10.255.255.1"]:  # refused; black hole (no answer)
        nxt = hooks_config(base, "m", False)["hooks"]["Stop"][0]["hooks"][1]
        t0 = time.time()
        r = run_next(nxt, timeout=10)
        assert (r.returncode, r.stdout, r.stderr) == (0, b"", b""), base
        assert time.time() - t0 < 3, base  # --connect-timeout 1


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
    assert n == N_HOOKS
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
    assert "CONNECTED" in where.stdout and f"({N_HOOKS} hooks)" in where.stdout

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
