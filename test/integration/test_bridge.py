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
                                 headers={"X-Tidbyt-Host": "mac-a"})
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
