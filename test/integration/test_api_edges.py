"""Edges of the HTTP API over every link (direct / USB tether / WiFi): focus words, bad input, a full prompt
table, hostile names on the status page. The unit suites cover the logic; these check it survives the transports
(bridge framing, empty 202 bodies, parked sockets, HTML over the wire)."""
import json
import time

from simfixtures import FIXTURES
from test_sim_contract import in_thread


def test_focus_endpoint_sets_and_clears_the_word(sim):
    sim.hook("user_prompt_submit")
    sid = sim.state()["sessions"][0]["session_id"]
    st, data = sim.request("POST", "/api/v1/focus", json.dumps({"session_id": sid, "label": "tests"}).encode())
    assert st == 200 and json.loads(data)["focus"] == "TESTS"
    assert sim.state()["sessions"][0]["focus"] == "TESTS"
    assert sim.request("POST", "/api/v1/focus", json.dumps({"session_id": sid, "label": ""}).encode())[0] == 200
    assert sim.state()["sessions"][0]["focus"] == ""
    assert sim.request("POST", "/api/v1/focus", b'{"label":"x"}')[0] == 400


def test_nickname_endpoint_and_session_details(sim):
    """/api/v1/nickname (the user's word; /api/v1/focus is the old name): set, read back in state + home, clear.
    State carries what the web page's Sessions section shows: repo, branch, title, folder, last heard."""
    body = {"session_id": "s-nick", "hook_event_name": "UserPromptSubmit", "cwd": "/Users/me/Developer/hdk",
            "prompt": "go", "tidbyt_branch": "main", "tidbyt_title": "Fix the stutter"}
    assert sim.request("POST", "/hooks", json.dumps(body).encode())[0] == 200
    st, data = sim.request("POST", "/api/v1/nickname", json.dumps({"session_id": "s-nick", "nickname": "stutter"}).encode())
    r = json.loads(data)
    assert st == 200 and r["nickname"] == "STUTTER" and r["branch"] == "main"
    s = sim.state()["sessions"][0]
    assert (s["nickname"], s["branch"], s["title"], s["cwd"]) == ("STUTTER", "main", "Fix the stutter", "/Users/me/Developer/hdk")
    assert s["seen_s"] >= 0 and s["waiting"] == 0
    home = json.loads(sim.request("GET", "/api/v1/home", token=None)[1])
    assert home["sessions"][0]["nickname"] == "STUTTER" and home["sessions"][0]["branch"] == "main"
    assert "cwd" not in home["sessions"][0] and "title" not in home["sessions"][0]  # home is public: shallow
    assert sim.request("POST", "/api/v1/nickname", json.dumps({"session_id": "s-nick", "nickname": ""}).encode())[0] == 200
    assert sim.state()["sessions"][0]["nickname"] == ""
    assert sim.request("POST", "/api/v1/nickname", b'{"session_id":"s-nick"}')[0] == 400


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
