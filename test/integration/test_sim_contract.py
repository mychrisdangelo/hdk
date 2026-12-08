"""HTTP contract tests against the real simulator process (same core as the device)."""
import json
import socket
import threading
import time

import pytest

from simfixtures import FIXTURES


def in_thread(fn, *args, **kw):
    """Run a blocking call (e.g. a parked hook) in the background; .result() joins and returns."""
    box = {}
    t = threading.Thread(target=lambda: box.update(r=fn(*args, **kw)), daemon=True)
    t.start()
    t.result = lambda timeout=10: (t.join(timeout), box.get("r"))[1]
    return t


def test_health_is_public_and_reports_counts(sim):
    status, data = sim.request("GET", "/api/v1/health", token=None)
    body = json.loads(data)
    assert status == 200 and body["ok"] and body["name"] == "claude-tidbyt" and body["api"] == 1
    status, data = sim.request("GET", "/api/v1/health")  # with the token (if any): the full picture
    assert json.loads(data)["sessions"] == 0


def test_status_hooks_build_sessions_per_machine(sim):
    for host in ["mac-a", "mac-b"]:
        assert sim.hook("session_start", host=host) == (200, {})
        sim.hook("user_prompt_submit", host=host)
    sim.hook("pre_tool_use_bash", host="mac-b")
    st = sim.state()
    by_host = {s["host"]: s for s in st["sessions"]}
    assert set(by_host) == {"mac-a", "mac-b"}
    assert by_host["mac-a"]["status"] == "thinking" and by_host["mac-a"]["project"] == "hdk"
    assert by_host["mac-b"]["status"] == "tool" and by_host["mac-b"]["tool"] == "Bash"


def test_permission_parks_and_cross_allows(sim):
    t = in_thread(sim.hook, "permission_request_bash", decide=True)
    sim.wait_pending(1)
    # the server is not blocked by the parked request
    assert sim.hook("pre_tool_use_bash", host="mac-z") == (200, {})
    sim.press("cross")
    status, reply = t.result()
    assert status == 200
    assert reply["hookSpecificOutput"]["decision"] == {"behavior": "allow"}
    assert sim.state()["pending"] == []


def test_deny_and_always_allow(sim):
    t = in_thread(sim.hook, "permission_request_bash", decide=True)
    sim.wait_pending(1)
    sim.press("triangle")
    assert t.result()[1]["hookSpecificOutput"]["decision"]["behavior"] == "deny"
    t = in_thread(sim.hook, "permission_request_bash", decide=True)
    sim.wait_pending(1)
    sim.press("cross", hold=["r2"])
    d = t.result()[1]["hookSpecificOutput"]["decision"]
    assert d["behavior"] == "allow" and d["updatedPermissions"][0]["type"] == "addRules"


def test_prompts_from_three_machines_are_answered_in_order(sim):
    threads = []
    for host in ["mac-a", "mac-b", "mac-c"]:
        threads.append(in_thread(sim.hook, "permission_request_bash", host=host, decide=True))
        sim.wait_pending(len(threads))
    for button in ["cross", "triangle", "cross"]:
        sim.press(button)
    got = [t.result()[1]["hookSpecificOutput"]["decision"]["behavior"] for t in threads]
    assert got == ["allow", "deny", "allow"]


def test_ask_user_question_round_trip(sim):
    t = in_thread(sim.hook, "pre_tool_use_ask", decide=True)
    sim.wait_pending(1)
    for b in ["down", "cross", "cross", "down", "down", "cross", "square"]:
        sim.press(b)
    out = t.result()[1]["hookSpecificOutput"]
    assert out["permissionDecision"] == "allow"
    assert out["updatedInput"]["answers"] == {
        "Which framework should the dashboard use?": "Vue",
        "Which extras do you want?": "Tests, CI",
    }
    assert len(out["updatedInput"]["questions"]) == 2


@pytest.mark.sim_args("--timeout-ms", "400")
def test_device_timeout_returns_empty_so_terminal_asks(sim):
    t0 = time.time()
    status, reply = sim.hook("permission_request_bash", decide=True)
    assert status == 200 and reply == {}
    assert 0.3 < time.time() - t0 < 3


def test_client_hangup_clears_the_prompt(sim):
    body = (FIXTURES / "permission_request_bash.json").read_bytes()
    s = sim.raw_post("/hooks/decide", body)
    sim.wait_pending(1)
    s.close()  # e.g. the user answered in the terminal and Claude Code dropped the hook
    sim.wait_pending(0)
    assert sim.state()["view"] == "home"


def test_large_payload_is_accepted(sim):
    big = json.loads((FIXTURES / "pre_tool_use_bash.json").read_text())
    big["tool_name"] = "Write"
    big["tool_input"] = {"file_path": "/tmp/big.txt", "content": "x" * 600_000}
    status, data = sim.request("POST", "/hooks", json.dumps(big).encode(), host="mac-a")
    assert status == 200
    assert sim.state()["sessions"][0]["detail"] == "big.txt"


def test_screen_endpoint_returns_ppm(sim):
    sim.hook("session_start")
    status, data = sim.request("GET", "/api/v1/screen.ppm")
    assert status == 200 and data.startswith(b"P6\n64 32\n255\n") and len(data) == 13 + 64 * 32 * 3


@pytest.mark.sim_args("--token", "s3cret")
def test_token_required_when_configured(sim):
    assert sim.request("GET", "/api/v1/health", token=None)[0] == 200
    if sim.tethered:  # the USB cable is trusted: physical access beats any token
        assert sim.hook("session_start", token=None) == (200, {})
        return
    assert sim.hook("session_start", token=None)[0] == 401
    assert sim.hook("session_start", token="wrong")[0] == 401
    assert sim.hook("session_start") == (200, {})
