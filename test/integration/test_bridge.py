"""Bridge failure modes: Claude Code must never hang because the Tidbyt is unplugged or rebooting."""
import json
import subprocess
import sys
import time
import urllib.request

import pytest

from simfixtures import FIXTURES, ROOT, _wait_line, free_port
from test_sim_contract import in_thread


def start_bridge(port_path: str, name: str):
    http = free_port()
    p = subprocess.Popen([sys.executable, str(ROOT / "tools" / "bridge.py"), "--port", port_path, "--http-port", str(http),
                          "--log", str(ROOT / "logs" / f"bridge-test-{name}.log"), "--device-log", ""],
                         cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    _wait_line(p, "bridge ready")
    return p, f"http://127.0.0.1:{http}"


def post(base, path, fixture, timeout=10):
    req = urllib.request.Request(base + path, data=(FIXTURES / f"{fixture}.json").read_bytes(), method="POST",
                                 headers={"X-Tidbyt-Host": "mac-a", "Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, json.loads(r.read())
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read())


def health(base):
    return json.loads(urllib.request.urlopen(base + "/bridge/health", timeout=2).read())


def test_unplugged_device_never_blocks_claude():
    p, base = start_bridge("/dev/does-not-exist", "unplugged")
    try:
        t0 = time.time()
        assert post(base, "/hooks/decide", "permission_request_bash") == (200, {})
        assert post(base, "/hooks", "pre_tool_use_bash") == (200, {})
        assert time.time() - t0 < 1
        code, body = post(base, "/api/v1/input", "session_start")
        assert code == 503 and body["bridge"]
        h = health(base)
        assert h["device"] is False and h["offline_replies"] == 3
    finally:
        p.terminate()


def test_losing_the_device_releases_a_parked_prompt():
    sim = subprocess.Popen([str(ROOT / ".pio/build/sim/program"), "--port", str(free_port()), "--tether"], cwd=ROOT,
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    pty = _wait_line(sim, "tether pty ").split()[-1]
    _wait_line(sim, "sim ready")
    p, base = start_bridge(pty, "device-lost")
    try:
        end = time.time() + 5
        while not health(base)["device"] and time.time() < end:
            time.sleep(0.05)
        t = in_thread(post, base, "/hooks/decide", "permission_request_bash")
        time.sleep(0.5)
        assert t.is_alive(), "should be parked on the device"
        sim.kill()  # USB unplugged / device crashed
        t0 = time.time()
        assert t.result(timeout=10) == (200, {})
        assert time.time() - t0 < 5
        assert post(base, "/hooks", "pre_tool_use_bash") == (200, {})  # still answering while offline
    finally:
        p.terminate()
        sim.kill()


@pytest.mark.parametrize("limit,expect_trim", [(1024, True), (0, False)])
def test_huge_hook_fields_are_trimmed_before_the_wire(limit, expect_trim):
    from importlib import import_module
    sys.path.insert(0, str(ROOT / "tools"))
    bridge = import_module("bridge")
    br = bridge.Bridge(type("A", (), {"max_field": limit, "device_log": "", "relay": False, "port": None})())
    doc = json.loads((FIXTURES / "pre_tool_use_bash.json").read_text())
    doc["tool_input"]["command"] = "x" * 50_000
    out = json.loads(br.compact(json.dumps(doc).encode()))
    assert (len(out["tool_input"]["command"]) < 1100) == expect_trim
    assert out["session_id"] == doc["session_id"] and out["hook_event_name"] == "PreToolUse"
    ask = json.loads((FIXTURES / "pre_tool_use_ask.json").read_text())
    ask["tool_input"]["questions"][0]["question"] = "q" * 5000
    assert json.loads(br.compact(json.dumps(ask).encode())) == ask  # echoed back verbatim: never altered


# ---------------------------------------------------------------- hardening (security review 2026-12-07)

def _bridge_module():
    from importlib import import_module
    sys.path.insert(0, str(ROOT / "tools"))
    return import_module("bridge")


@pytest.mark.parametrize("method,ip,headers,relay,refused", [
    ("POST", "127.0.0.1", {"Host": "127.0.0.1:8064", "Content-Type": "application/json"}, False, False),  # a hook
    ("POST", "127.0.0.1", {"Host": "localhost:8064", "Content-Type": "application/json; charset=utf-8"}, False, False),
    ("GET", "127.0.0.1", {"Host": "127.0.0.1:8064"}, False, False),  # the page, tb.py screen/health
    ("GET", "127.0.0.1", {"Host": "localhost"}, False, False),  # port-less loopback name: still this Mac
    ("GET", "127.0.0.1", {"Host": "127.0.0.1:9999"}, False, True),  # some other local port
    ("POST", "127.0.0.1", {"Host": "127.0.0.1:8064", "Origin": "http://127.0.0.1:8064",
                           "Content-Type": "application/json"}, False, False),  # the bridge's own web page
    ("POST", "127.0.0.1", {"Host": "127.0.0.1:8064", "Content-Type": "text/plain"}, False, True),  # no-cors CSRF
    ("POST", "127.0.0.1", {"Host": "127.0.0.1:8064"}, False, True),  # Blob body: no Content-Type at all
    ("POST", "127.0.0.1", {"Host": "127.0.0.1:8064", "Origin": "https://evil.example",
                           "Content-Type": "application/json"}, False, True),  # cross-site
    ("POST", "127.0.0.1", {"Host": "127.0.0.1:8064", "Origin": "null", "Content-Type": "application/json"}, False, True),
    ("GET", "127.0.0.1", {"Host": "rebind.evil.example:8064"}, False, True),  # DNS rebinding
    ("GET", "127.0.0.1", {}, False, True),  # no Host at all
    ("GET", "192.168.4.20", {"Host": "192.168.4.10:8064"}, False, True),  # another machine, relay off
    ("POST", "192.168.4.20", {"Host": "mac.local:8064", "Content-Type": "application/json"}, True, False),  # relay on
])
def test_guard_refuses_web_pages_and_strangers(method, ip, headers, relay, refused):
    why = _bridge_module().guard(method, ip, headers, 8064, relay)
    assert (why is not None) == refused, why


def _sim_with_bridge(name, token=None):
    extra = ["--token", token] if token else []
    sim = subprocess.Popen([str(ROOT / ".pio/build/sim/program"), "--port", str(free_port()), "--tether", *extra], cwd=ROOT,
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    pty = _wait_line(sim, "tether pty ").split()[-1]
    _wait_line(sim, "sim ready")
    p, base = start_bridge(pty, name)
    end = time.time() + 5
    while not health(base)["device"] and time.time() < end:
        time.sleep(0.05)
    return sim, p, base


def _call(base, path, body=None, headers=None):
    req = urllib.request.Request(base + path, data=body, method="POST" if body is not None else "GET", headers=headers or {})
    try:
        with urllib.request.urlopen(req, timeout=5) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


def test_bridge_refuses_a_cross_site_press_end_to_end():
    sim, p, base = _sim_with_bridge("csrf")
    try:
        press = b'{"button":"cross","hold":["r2"]}'
        code, body = _call(base, "/api/v1/input", press, {"Content-Type": "text/plain"})  # what a no-cors page sends
        assert code == 403 and b"Content-Type" in body
        code, _ = _call(base, "/api/v1/input", press, {"Content-Type": "application/json", "Origin": "https://evil.example"})
        assert code == 403
        assert health(base)["refused"] == 2
        code, _ = _call(base, "/api/v1/input", press, {"Content-Type": "application/json"})  # tb.py / the page
        assert code == 200
        assert _call(base, "/api/v1/health")[0] == 200
    finally:
        p.terminate()
        sim.kill()


def test_relayed_requests_are_untrusted_on_the_device():
    """The tether marker "!POST" (bridge --relay, another machine): the device/sim treats it like WiFi — a token is
    needed — while the same request from this Mac (no marker) is the trusted cable."""
    sys.path.insert(0, str(ROOT / "tools"))
    import tether
    sim = subprocess.Popen([str(ROOT / ".pio/build/sim/program"), "--port", str(free_port()), "--tether", "--token",
                            "relay-test-token"], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    pty = _wait_line(sim, "tether pty ").split()[-1]
    _wait_line(sim, "sim ready")
    link = tether.Link(tether.open_port(pty))
    try:
        link.reset()
        body = b'{"button":"down"}'
        assert link.request("POST", "/api/v1/input", body)[0] == 200  # the cable: trusted
        assert link.request("POST", "/api/v1/input", body, relayed=True)[0] == 401  # relayed, no token
        assert link.request("GET", "/api/v1/state", relayed=True)[0] == 401
        assert link.request("POST", "/api/v1/input", body, token="relay-test-token", relayed=True)[0] == 200
        assert link.request("POST", "/api/v1/wifi", b'{"ssid":"x","password":"y"}', token="relay-test-token",
                            relayed=True)[0] in (401, 403)  # never the setup network's rights
    finally:
        link.close()
        sim.kill()
