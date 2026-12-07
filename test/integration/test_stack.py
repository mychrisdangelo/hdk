"""The core on a device-sized stack (planning §7b "Stack"). The simulator runs every core call on a thread with exactly
the shell task's stack (SHELL_STACK_BYTES, core/core.h) and a guard page under it, so a path that would overflow the
Tidbyt crashes the sim here; /api/v1/health "device" reports the high-water mark like the device's stack_free_shell.

* the guard really catches an overflow (sim --stack-selftest);
* bodies nested deeper than JSON_MAX_DEPTH are refused before cJSON recurses (that crashed the core: a hook ~45 deep,
  or `[[[[…` to the unauthenticated POST /api/v1/pair);
* a hostile workload (big hooks, a full house of sessions, a full prompt table, every screen, pairing, web pages,
  games) leaves at least STACK_MARGIN bytes free. Host frames are bigger than Xtensa's for our code (~1.8x by
  -fstack-usage) but macOS printf and Xtensa newlib printf differ too: see planning.md §7b for the calibration
  against `tb.py stack`.
"""
import json
import re
import subprocess
import threading
import time

import pytest

from simfixtures import FIXTURES, ROOT, SIM

STACK_MARGIN = 2048  # bytes that must stay free after the hostile workload
SHELL_STACK = int(re.search(r"#define\s+SHELL_STACK_BYTES\s+(\d+)", (ROOT / "src/core/core.h").read_text()).group(1))


def device_stack(sim) -> dict:
    st, data = sim.request("GET", "/api/v1/health")
    assert st == 200, data
    return json.loads(data).get("device", {})


def test_guard_page_turns_an_overflow_into_a_crash():
    ok = subprocess.run([str(SIM), "--stack-selftest", "3000"], capture_output=True, text=True, timeout=20)
    assert ok.returncode == 0, ok.stderr
    m = re.search(r"size (\d+) avail (\d+) used_max (\d+) free_min (\d+)", ok.stdout)
    assert m, ok.stdout
    size, avail, used, free = map(int, m.groups())
    print(f"\nselftest 3000: size {size} avail {avail} used {used} free {free}")
    assert size == SHELL_STACK and SHELL_STACK - 256 < avail <= SHELL_STACK
    assert used >= 3000 and used + free == avail
    bad = subprocess.run([str(SIM), "--stack-selftest", str(SHELL_STACK + 4096)], capture_output=True, text=True, timeout=20)
    assert bad.returncode != 0
    assert "CORE STACK OVERFLOW" in bad.stderr


def test_core_stack_can_be_turned_off():
    r = subprocess.run([str(SIM), "--core-stack", "0", "--stack-selftest", str(SHELL_STACK * 2)], capture_output=True,
                       text=True, timeout=20)
    assert r.returncode == 0 and "selftest ok" in r.stdout, r.stderr


NESTED = [b"[" * n + b"]" * n for n in (40, 1000)] + [b'{"a":' * 60 + b"1" + b"}" * 60]


def test_deep_json_is_refused_not_a_crash(sim):
    if sim.kind.startswith("device"):
        pytest.skip("would crash a Tidbyt running firmware without the depth guard")
    hook = (b'{"session_id":"s","hook_event_name":"PreToolUse","tool_name":"Bash","tool_input":' + b'{"a":' * 60 + b"1"
            + b"}" * 60 + b"}")
    for path, body in [("/hooks", hook), ("/hooks/decide", hook.replace(b"PreToolUse", b"PermissionRequest"))] + [
            (p, n) for n in NESTED for p in ("/api/v1/pair", "/api/v1/input", "/api/v1/focus", "/api/v1/display",
                                             "/hooks", "/api/v1/answer")]:
        st, _ = sim.request("POST", path, body, token=None if path == "/api/v1/pair" else "default")
        assert st in (400, 401, 404) or (path == "/api/v1/pair" and st < 500), (path, body[:20], st)
    # within the limit (Claude Code nests ~6) still works
    ok = (b'{"session_id":"s","hook_event_name":"PreToolUse","tool_name":"Bash","tool_input":{"command":"ls",'
          b'"deep":' + b"[" * 20 + b"]" * 20 + b"}}")
    assert sim.request("POST", "/hooks", ok)[0] == 200
    assert sim.state()["sessions"], "sim died or dropped the hook"
    d = device_stack(sim)
    print(f"\n[{sim.kind}] after nested bodies: stack free {d.get('stack_free_shell')} used {d.get('stack_used_shell_max')}")


# ---------------------------------------------------------------- the hostile workload

HOSTILE = "‮<b>\"'&é漢字🙂\\" * 3
ASCII_HOSTILE = "<b>\"'&x&amp;%00"  # header-safe (latin-1)


def hook(sim, body: dict, decide=False, host="mac-a", timeout=10):
    return sim.request("POST", "/hooks/decide" if decide else "/hooks", json.dumps(body).encode(), host=host, timeout=timeout)


def deep(n: int):
    v = "leaf"
    for i in range(n):
        v = {"k%d" % i: [v]} if i % 2 else {"k%d" % i: v}
    return v


def in_thread(fn, *a, **kw):
    out = {}
    t = threading.Thread(target=lambda: out.setdefault("r", fn(*a, **kw)), daemon=True)
    t.start()
    t.result = lambda: (t.join(30), out.get("r"))[1]
    return t


def every_menu_row(sim):
    sim.press("ps")
    seen = []
    for _ in range(40):
        row = sim.state().get("menu_row")
        if seen and row == seen[0]:  # wrapped around
            break
        seen.append(row)
        sim.press("down")
    return seen


def workload(sim):
    big = "x" * 300_000 + HOSTILE
    # a full house of sessions (APP_MAX_SESSIONS = 12, then one more), from hosts with hostile names
    for i in range(13):
        host = f"host-{i % 3}-{ASCII_HOSTILE}" + "-very-long-machine-name" * 2
        sid = f"sess-{i:02d}-{HOSTILE[:8]}"
        cwd = "/Users/me/" + "deep/" * 40 + HOSTILE
        assert hook(sim, {"hook_event_name": "SessionStart", "session_id": sid, "cwd": cwd}, host=host)[0] == 200
        assert hook(sim, {"hook_event_name": "UserPromptSubmit", "session_id": sid, "cwd": cwd,
                          "prompt": big[:60_000]}, host=host)[0] == 200
        assert hook(sim, {"hook_event_name": "PreToolUse", "session_id": sid, "cwd": cwd, "tool_name": "Bash",
                          "tool_input": {"command": big, "description": HOSTILE * 4, "nested": deep(14)}},
                    host=host)[0] == 200
        assert hook(sim, {"hook_event_name": "PostToolUse", "session_id": sid, "cwd": cwd, "tool_name": "Write",
                          "tool_input": {"file_path": "/x/" + HOSTILE * 10, "content": big},
                          "tool_response": {"stdout": big[:100_000], "nested": deep(14)}}, host=host)[0] == 200
        assert hook(sim, {"hook_event_name": "Notification", "session_id": sid, "message": HOSTILE * 20,
                          "notification_type": "idle_prompt"}, host=host)[0] == 200
    # a full prompt table: 8 parked (APP_MAX_PENDING) + one answered at once; deep suggestions = deep reply parse
    sugg = [{"type": "addRules", "rules": [{"toolName": "Bash", "ruleContent": HOSTILE * 8, "extra": deep(12)}],
             "behavior": "allow", "destination": "localSettings"}]
    asks = []
    for i in range(8):
        sid = f"sess-{i:02d}-{HOSTILE[:8]}"
        if i % 2:
            body = json.loads((FIXTURES / "pre_tool_use_ask.json").read_text())
            body["session_id"] = sid
            body["tool_input"]["questions"] = [
                {"question": HOSTILE * 6 + str(q), "header": HOSTILE[:12], "multiSelect": bool(q % 2),
                 "options": [{"label": f"{HOSTILE[:10]}{o}", "description": HOSTILE * 3} for o in range(4)]}
                for q in range(4)]
        else:
            body = {"hook_event_name": "PermissionRequest", "session_id": sid, "tool_name": "Bash",
                    "tool_input": {"command": big[:50_000], "description": HOSTILE * 5, "nested": deep(14)},
                    "permission_suggestions": sugg}
        asks.append(in_thread(hook, sim, body, True, f"host-{i % 3}-{ASCII_HOSTILE}" + "-very-long-machine-name" * 2, 60))
    sim.wait_pending(8, timeout=15)
    assert hook(sim, {"hook_event_name": "PermissionRequest", "session_id": "extra", "tool_name": "Bash",
                      "tool_input": {"command": "ls"}}, decide=True)[0] == 200
    # walk the prompts: move the focus everywhere, open the menu over them, then answer each (always-allow = the
    # suggestions parse; AskUserQuestion = answers JSON)
    for _ in range(8):
        for b in ("right", "right", "right", "left", "down", "up", "square", "triangle", "l1", "r1"):
            sim.press(b)
        sim.press("right")
        sim.press("cross")
        time.sleep(0.05)
    for t in asks:
        t.result()
    sim.request("POST", "/api/v1/reset", b"")
    # every screen on the PS menu: open each row, mash buttons, let it render and tick, back out
    rows = every_menu_row(sim)
    for i in range(len(rows)):
        sim.press("ps")
        for _ in range(i):
            sim.press("down")
        sim.press("cross")
        for b in ("cross", "up", "left", "down", "right", "square", "triangle", "options", "options", "l1", "r1",
                  "r2", "cross"):
            sim.press(b)
        time.sleep(0.15)  # frames + game ticks
        sim.press("circle")
        sim.press("circle")
    # pairing overlay (unauthenticated request), refused on the controller
    st, _ = sim.request("POST", "/api/v1/pair", json.dumps({"name": HOSTILE * 4}).encode(), token=None)
    assert st in (202, 429), st
    time.sleep(0.1)
    sim.press("circle")
    # web pages, state, screen
    for path in ("/", "/claude", "/admin", "/status", "/setup", "/connect.py", "/connect.md", "/api/v1/home",
                 "/api/v1/state", "/api/v1/screen.ppm", "/api/v1/health", "/api/v1/display"):
        sim.request("GET", path)
    sid = "sess-00-" + HOSTILE[:8]
    sim.request("POST", "/api/v1/focus", json.dumps({"session_id": sid, "label": HOSTILE}).encode())
    sim.request("POST", "/api/v1/display", b'{"order":"brg"}')
    sim.request("POST", "/api/v1/display", b'{"order":"rgb"}')
    time.sleep(0.2)
    return rows


def test_hostile_workload_leaves_stack_margin(sim):
    before = device_stack(sim)
    if "stack_free_shell" not in before:
        pytest.skip("no stack report (sim built with --core-stack 0?)")
    rows = workload(sim)
    d = device_stack(sim)
    print(f"\n[{sim.kind}] {len(rows)} menu rows; stack: idle used {before.get('stack_used_shell_max')} -> after "
          f"workload used {d.get('stack_used_shell_max')} free {d['stack_free_shell']} of {d.get('stack_size_shell', SHELL_STACK)}"
          f" ({d.get('core_jobs')} core calls, {d.get('frames')} frames)")
    assert d.get("frames", 1) > 0
    assert d["stack_free_shell"] >= STACK_MARGIN, d
