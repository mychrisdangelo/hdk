"""Integration fixtures: build the simulator once, start a fresh instance per test on a free port."""
import json
import socket
import subprocess
import time
import urllib.error
import urllib.request
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "test" / "fixtures"
SIM = ROOT / ".pio" / "build" / "sim" / "program"


@pytest.fixture(scope="session", autouse=True)
def build_sim():
    subprocess.run(["pio", "run", "-e", "sim"], cwd=ROOT, check=True, capture_output=True)
    assert SIM.exists()


def free_port() -> int:
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class Sim:
    def __init__(self, port: int, token: str | None, proc: subprocess.Popen):
        self.base, self.token, self.proc = f"http://127.0.0.1:{port}", token, proc

    def request(self, method: str, path: str, body: bytes | None = None, host: str | None = None,
                token: str | None = "default", timeout: float = 10) -> tuple[int, bytes]:
        req = urllib.request.Request(self.base + path, data=body, method=method)
        req.add_header("Content-Type", "application/json")
        tok = self.token if token == "default" else token
        if tok:
            req.add_header("X-Tidbyt-Token", tok)
        if host:
            req.add_header("X-Tidbyt-Host", host)
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:
                return r.status, r.read()
        except urllib.error.HTTPError as e:
            return e.code, e.read()

    def hook(self, fixture: str, host: str = "mac-a", decide: bool = False, **kw):
        body = (FIXTURES / f"{fixture}.json").read_bytes()
        status, data = self.request("POST", "/hooks/decide" if decide else "/hooks", body, host=host, **kw)
        return status, json.loads(data) if data else None

    def press(self, button: str, hold: list[str] | None = None):
        status, _ = self.request("POST", "/api/v1/input", json.dumps({"button": button, "hold": hold or []}).encode())
        assert status == 200

    def state(self) -> dict:
        status, data = self.request("GET", "/api/v1/state")
        assert status == 200
        return json.loads(data)

    def wait_pending(self, n: int, timeout: float = 5):
        end = time.time() + timeout
        while time.time() < end:
            if len(self.state()["pending"]) == n:
                return
            time.sleep(0.02)
        raise AssertionError(f"expected {n} pending, have {self.state()['pending']}")


@pytest.fixture
def sim(request):
    marker = request.node.get_closest_marker("sim_args")
    extra = list(marker.args) if marker else []
    token = None
    if "--token" in extra:
        token = extra[extra.index("--token") + 1]
    port = free_port()
    log = open(ROOT / "logs" / f"sim-test-{request.node.name}.log", "w")
    proc = subprocess.Popen([str(SIM), "--port", str(port), *extra], cwd=ROOT, stdout=subprocess.PIPE,
                            stderr=log, text=True)
    assert proc.stdout.readline().startswith("sim ready"), "simulator did not start"
    s = Sim(port, token, proc)
    yield s
    proc.terminate()
    proc.wait(timeout=5)
    log.close()


def pytest_configure(config):
    config.addinivalue_line("markers", "sim_args(*args): extra simulator command-line args")
