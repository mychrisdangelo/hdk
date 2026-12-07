"""Edges of the HTTP API over every link (direct / USB tether / WiFi): MCP, focus words, bad input, a full prompt
table, hostile names on the status page. The unit suites cover the logic; these check it survives the transports
(bridge framing, empty 202 bodies, parked sockets, HTML over the wire)."""
import json
import time

from simfixtures import FIXTURES
from test_sim_contract import in_thread


def rpc(sim, body, **kw):
    status, data = sim.request("POST", "/mcp", json.dumps(body).encode() if not isinstance(body, bytes) else body, **kw)
    return status, (json.loads(data) if data else None)


def test_mcp_handshake_and_tools(sim):
    st, r = rpc(sim, {"jsonrpc": "2.0", "id": 1, "method": "initialize",
                      "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "t"}}})
    assert st == 200 and r["id"] == 1 and r["result"]["protocolVersion"] == "2025-06-18"
    assert "tools" in r["result"]["capabilities"]
    st, r = rpc(sim, {"jsonrpc": "2.0", "method": "notifications/initialized"})
    assert st == 202 and r is None  # accepted, no body (the bridge must pass an empty 202 through)
    st, r = rpc(sim, {"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
    assert [t["name"] for t in r["result"]["tools"]] == ["status", "set_focus"]
    st, r = rpc(sim, b"not json")
    assert st == 200 and r["error"]["code"] == -32700
    assert sim.request("GET", "/mcp")[0] == 405
    if sim.token:  # WiFi: same token as every other endpoint
        assert rpc(sim, {"jsonrpc": "2.0", "id": 3, "method": "tools/list"}, token=None)[0] == 401


def test_mcp_set_focus_labels_the_calling_session(sim):
    pre = {"hook_event_name": "PreToolUse", "session_id": "mcp-sess", "cwd": "/x/proj",
           "tool_name": "mcp__tidbyt__set_focus", "tool_input": {"label": "cli"}}
    assert sim.request("POST", "/hooks", json.dumps(pre).encode(), host="mac-a")[0] == 200
    st, r = rpc(sim, {"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                      "params": {"name": "set_focus", "arguments": {"label": "cli"}}}, host="mac-a")
    assert st == 200 and "isError" not in r["result"], r
    assert [s["focus"] for s in sim.state()["sessions"]] == ["CLI"]
    st, r = rpc(sim, {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "status"}})
    assert "proj @ mac-a" in r["result"]["content"][0]["text"]


def test_focus_endpoint_sets_and_clears_the_word(sim):
    sim.hook("user_prompt_submit")
    sid = sim.state()["sessions"][0]["session_id"]
    st, data = sim.request("POST", "/api/v1/focus", json.dumps({"session_id": sid, "label": "tests"}).encode())
    assert st == 200 and json.loads(data)["focus"] == "TESTS"
    assert sim.state()["sessions"][0]["focus"] == "TESTS"
    assert sim.request("POST", "/api/v1/focus", json.dumps({"session_id": sid, "label": ""}).encode())[0] == 200
    assert sim.state()["sessions"][0]["focus"] == ""
    assert sim.request("POST", "/api/v1/focus", b'{"label":"x"}')[0] == 400


def test_malformed_requests_are_400_and_change_nothing(sim):
    for body in (b"garbage", b"", b"[]", b'{"hook_event_name":"Stop"}', b'{"hook_event_name":"PermissionRequest","session_id"'):
        assert sim.request("POST", "/hooks", body)[0] == 400, body
        assert sim.request("POST", "/hooks/decide", body)[0] == 400, body
    for body in (b'{"button":"banana"}', b"{}", b"nope"):
        assert sim.request("POST", "/api/v1/input", body)[0] == 400, body
    st = sim.state()
    assert st["sessions"] == [] and st["pending"] == [] and st["view"] == "home"
    assert sim.request("GET", "/no/such/path")[0] == 404


def test_full_prompt_table_answers_the_extra_prompt_at_once(sim):
    """APP_MAX_PENDING (8) parked at once over one link; the 9th is answered {} at once (terminal asks)."""
    body = (FIXTURES / "permission_request_bash.json").read_bytes()
    parked = [in_thread(sim.request, "POST", "/hooks/decide", body, host=f"mac-{i}", timeout=30) for i in range(8)]
    sim.wait_pending(8)
    t0 = time.time()
    status, data = sim.request("POST", "/hooks/decide", body, host="mac-9")
    assert status == 200 and json.loads(data) == {} and time.time() - t0 < 3
    assert sim.request("POST", "/api/v1/reset", b"")[0] == 200  # releases all eight with {}
    for t in parked:
        status, data = t.result()
        assert status == 200 and json.loads(data) == {}
    assert sim.state()["pending"] == []


def test_long_machine_name_stays_one_session(sim):
    host = "Christophers-MacBook-Pro-2024"
    for fx in ("session_start", "user_prompt_submit", "pre_tool_use_bash"):
        assert sim.hook(fx, host=host)[0] == 200
    sessions = sim.state()["sessions"]
    assert len(sessions) == 1 and sessions[0]["status"] == "tool"


def test_status_page_escapes_hostile_names(sim):
    hook = {"hook_event_name": "UserPromptSubmit", "session_id": "s1", "cwd": "/x/<svg onload=alert(1)>",
            "prompt": "secret prompt text"}
    assert sim.request("POST", "/hooks", json.dumps(hook).encode(), host="<b>x</b>&\"'")[0] == 200
    st, html = sim.request("GET", "/status", token=None)
    html = html.decode()
    assert st == 200
    # the browser page builds its rows with textContent from /api/v1/home: valid JSON, no prompt text
    st, home = sim.request("GET", "/api/v1/home", token=None)
    assert st == 200 and json.loads(home) and b"secret prompt text" not in home
    assert "<svg" not in html and "&lt;svg onload=alert(1)&gt;" in html
    assert "<b>x" not in html and "&lt;b&gt;x&lt;/b&gt;&amp;&quot;&#39;" in html
    assert "secret prompt text" not in html  # no prompts / commands on the open page
    if sim.token:
        assert sim.token not in html
