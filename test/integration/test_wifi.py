"""The device on WiFi: an untrusted network link. Runs against the simulator in --wifi mode (param "wifi") and,
with TIDBYT_URL=http://claude-tidbyt.local, against the real Tidbyt over WiFi (param "device")."""
import json
import statistics
import time

import pytest

from simfixtures import FIXTURES
from test_sim_contract import in_thread


@pytest.fixture
def net(sim):
    if sim.tethered or not sim.token:
        pytest.skip("network-only behaviour (needs an untrusted link with a token)")
    return sim


def test_health_without_token_is_minimal(net):
    status, data = net.request("GET", "/api/v1/health", token=None)
    body = json.loads(data)
    assert status == 200 and body["ok"] and body["authed"] is False
    assert "sessions" not in body and "ip" not in body and "device" not in body
    full = json.loads(net.request("GET", "/api/v1/health")[1])
    assert full["authed"] is True and full["wifi"] == "up" and full["ip"] and full["mode"] == "wifi"
    # each unit answers its own name; claude-tidbyt.local only while no other Tidbyt has it
    assert full["mdns"].startswith("claude-tidbyt-") and full["mdns"].endswith(".local") and full["unit"].startswith("TIDBYT ")
    assert full["mdns_alias"] in ("claude-tidbyt.local", "")
    assert body["unit"] == full["unit"]  # the unit's name is public: tells two Tidbyts apart before pairing


def test_unauthenticated_hooks_are_refused_at_once_and_never_shown(net):
    t0 = time.time()
    assert net.hook("permission_request_bash", decide=True, token=None)[0] == 401
    assert net.hook("session_start", token=None)[0] == 401
    assert net.hook("pre_tool_use_ask", decide=True, token="nope")[0] == 401
    assert time.time() - t0 < 3, "401 must be immediate, never parked"
    st = net.state()
    assert st["sessions"] == [] and st["pending"] == [] and st["view"] == "home"


@pytest.mark.parametrize("method,path,body", [
    ("POST", "/api/v1/input", b'{"button":"cross"}'),
    ("GET", "/api/v1/state", None),
    ("GET", "/api/v1/screen.ppm", None),
    ("POST", "/api/v1/reset", b""),
    ("POST", "/api/v1/focus", b'{"session_id":"s","label":"x"}'),
    ("GET", "/api/v1/wifi", None),
])
def test_control_endpoints_need_the_token(net, method, path, body):
    assert net.request(method, path, body, token=None)[0] == 401
    assert net.request(method, path, body, token=net.token + "x")[0] == 401


def test_input_without_token_cannot_approve_a_prompt(net):
    t = in_thread(net.hook, "permission_request_bash", decide=True)
    net.wait_pending(1)
    assert net.request("POST", "/api/v1/input", b'{"button":"cross"}', token=None)[0] == 401
    assert len(net.state()["pending"]) == 1, "prompt must still be waiting"
    net.press("triangle")
    assert t.result()[1]["hookSpecificOutput"]["decision"]["behavior"] == "deny"


def test_two_sessions_parked_at_once_dont_block_the_server(sim):
    a = in_thread(sim.hook, "permission_request_bash", host="mac-a", decide=True, timeout=30)
    sim.wait_pending(1)
    b = in_thread(sim.hook, "pre_tool_use_ask", host="mac-b", decide=True, timeout=30)
    sim.wait_pending(2)
    for host in ("mac-a", "mac-b", "mac-c"):  # status hooks + health keep flowing while two are parked
        assert sim.hook("pre_tool_use_bash", host=host) == (200, {})
    assert sim.request("GET", "/api/v1/health")[0] == 200
    sim.press("cross")  # mac-a's permission (oldest first)
    assert a.result(15)[1]["hookSpecificOutput"]["decision"]["behavior"] == "allow"
    assert b.is_alive(), "mac-b's question is still waiting"
    for btn in ["cross", "cross", "down", "cross", "square"]:  # answer both questions
        sim.press(btn)
    out = b.result(15)[1]["hookSpecificOutput"]
    assert out["permissionDecision"] == "allow" and len(out["updatedInput"]["answers"]) == 2


def test_body_over_the_limit_is_413_not_a_crash(sim):
    if sim.tethered:
        pytest.skip("the USB bridge trims before the wire")
    big = json.loads((FIXTURES / "pre_tool_use_bash.json").read_text())
    big["tool_input"] = {"command": "x" * (1100 * 1024)}
    status, _ = sim.request("POST", "/hooks", json.dumps(big).encode(), host="mac-a", timeout=60)
    assert status == 413
    assert sim.request("GET", "/api/v1/health")[0] == 200  # still alive
    assert sim.hook("session_start") == (200, {})


def test_large_bash_hook_is_trimmed_and_parsed(sim):
    big = json.loads((FIXTURES / "pre_tool_use_bash.json").read_text())
    big["tool_input"]["command"] = "echo " + "y" * 400_000
    status, data = sim.request("POST", "/hooks", json.dumps(big).encode(), host="mac-a", timeout=60)
    assert (status, json.loads(data)) == (200, {})
    s = sim.state()["sessions"][0]
    # the session screen shows Claude's short description; it survived trimming the 400KB command
    assert s["tool"] == "Bash" and s["detail"] == big["tool_input"]["description"]


def test_long_ask_user_question_is_echoed_verbatim(sim):
    ask = json.loads((FIXTURES / "pre_tool_use_ask.json").read_text())
    long_q = "Which one? " + "lorem ipsum " * 400  # ~4.8KB: longer than any trim limit
    ask["tool_input"]["questions"][0]["question"] = long_q
    t = in_thread(sim.request, "POST", "/hooks/decide", json.dumps(ask).encode(), host="mac-a", timeout=30)
    sim.wait_pending(1)
    for btn in ["cross", "cross", "square"]:
        sim.press(btn)
    status, data = t.result(15)
    out = json.loads(data)["hookSpecificOutput"]["updatedInput"]
    assert status == 200 and out["questions"][0]["question"] == long_q and long_q in out["answers"]


def test_hook_latency(sim, capsys):
    """Round-trip of a status hook (what every tool call costs Claude Code). Printed for the device report."""
    times = []
    for _ in range(20):
        t0 = time.time()
        assert sim.hook("pre_tool_use_bash")[0] == 200
        times.append((time.time() - t0) * 1000)
    with capsys.disabled():
        print(f"\n[{getattr(sim, 'kind', '?')}] status hook RTT ms: median {statistics.median(times):.0f}, "
              f"max {max(times):.0f}, min {min(times):.0f}")
    assert statistics.median(times) < 1000
