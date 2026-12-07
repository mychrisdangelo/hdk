"""Integration fixtures: build the simulator once, start a fresh instance per test on a free port."""
import json
import socket
import os
import subprocess
import sys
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


DEVICE_URL = os.environ.get("TIDBYT_URL")  # http://127.0.0.1:8064 (USB bridge) or http://claude-tidbyt.local (WiFi)
WIFI_TOKEN = "wifi-test-token"  # the "wifi" param: sim behaving like the device on WiFi (untrusted link, token)


def device_token() -> str | None:
    """Token for the real device: $TIDBYT_TOKEN, else the one tools/tb.py baked in (.device-token, gitignored)."""
    if os.environ.get("TIDBYT_TOKEN"):
        return os.environ["TIDBYT_TOKEN"]
    f = ROOT / ".device-token"
    return f.read_text().strip() if f.exists() else None


def device_is_usb(url: str) -> bool:
    from urllib.parse import urlparse
    return urlparse(url).hostname in ("127.0.0.1", "localhost")


class Sim:
    def __init__(self, port: int | str, token: str | None, proc: subprocess.Popen | None):
        self.base = port if isinstance(port, str) else f"http://127.0.0.1:{port}"
        self.token, self.proc = token, proc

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

    def raw_post(self, path: str, body: bytes, token: str | None = "default") -> socket.socket:
        """Send a POST on a raw socket and leave it open (to hang up on a parked request later)."""
        from urllib.parse import urlparse
        u = urlparse(self.base)
        s = socket.create_connection((u.hostname, u.port or 80), timeout=10)
        tok = self.token if token == "default" else token
        head = (f"POST {path} HTTP/1.1\r\nHost: {u.hostname}\r\nContent-Type: application/json\r\n"
                f"X-Tidbyt-Host: mac-a\r\nContent-Length: {len(body)}\r\n")
        if tok:
            head += f"X-Tidbyt-Token: {tok}\r\n"
        s.sendall(head.encode() + b"\r\n" + body)
        return s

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


def _wait_line(proc, prefix: str, timeout: float = 10) -> str:
    end = time.time() + timeout
    while time.time() < end:
        line = proc.stdout.readline()
        if line.startswith(prefix):
            return line.strip()
        if not line and proc.poll() is not None:
            break
    raise AssertionError(f"process never printed {prefix!r}")


@pytest.fixture(params=["direct", "tether", "wifi"] + (["device"] if DEVICE_URL else []))
def sim(request):
    """The simulator reached directly over HTTP; through tools/bridge.py over the USB tether protocol (pty) with
    fake device logs interleaved — the path a real Tidbyt on USB takes; and as "wifi": an untrusted network
    link that needs the token, like the device's WiFi. "device" = the real Tidbyt at $TIDBYT_URL."""
    marker = request.node.get_closest_marker("sim_args")
    extra = list(marker.args) if marker else []
    if request.param == "wifi" and "--token" not in extra:
        extra += ["--token", WIFI_TOKEN]
    if request.param == "wifi":
        extra += ["--wifi"]
    token = extra[extra.index("--token") + 1] if "--token" in extra else None
    if request.param == "device":
        if extra:
            pytest.skip(f"needs simulator flags {extra}")
        s = Sim(DEVICE_URL.rstrip("/"), device_token(), None)
        status, _ = s.request("POST", "/api/v1/reset", b"")
        assert status == 200, f"device at {DEVICE_URL} not reachable / no reset ({status})"
        s.tethered = device_is_usb(DEVICE_URL)
        s.kind = "device-usb" if s.tethered else "device-wifi"
        yield s
        s.request("POST", "/api/v1/reset", b"")
        return
    import re
    name = re.sub(r"[^A-Za-z0-9_.-]+", "-", request.node.name).strip("-")
    (ROOT / "logs").mkdir(exist_ok=True)
    log = open(ROOT / "logs" / f"sim-test-{name}.log", "w")
    port = free_port()
    tethered = request.param == "tether"
    procs = []
    args = [str(SIM), "--port", str(port), *extra] + (["--tether", "--tether-noise"] if tethered else [])
    simp = subprocess.Popen(args, cwd=ROOT, stdout=subprocess.PIPE, stderr=log, text=True)
    procs.append(simp)
    base_port = port
    try:
        if tethered:
            pty = _wait_line(simp, "tether pty ").split()[-1]
        _wait_line(simp, "sim ready")
        if tethered:
            base_port = free_port()
            br = subprocess.Popen([sys.executable, str(ROOT / "tools" / "bridge.py"), "--port", pty, "--http-port", str(base_port),
                                   "--log", str(ROOT / "logs" / f"bridge-test-{name}.log"), "--device-log", ""],
                                  cwd=ROOT, stdout=subprocess.PIPE, stderr=log, text=True)
            procs.append(br)
            _wait_line(br, "bridge ready")
            end = time.time() + 10
            while time.time() < end:
                try:
                    h = json.loads(urllib.request.urlopen(f"http://127.0.0.1:{base_port}/bridge/health", timeout=2).read())
                    if h["device"] and h["device_hello"]:
                        break
                except OSError:
                    pass
                time.sleep(0.05)
            else:
                raise AssertionError("bridge never saw the simulator's HELLO")
        s = Sim(base_port, token, simp)
        s.tethered = tethered
        s.kind = request.param
        yield s
    finally:
        for pr in reversed(procs):
            pr.terminate()
            try:
                pr.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pr.kill()
        log.close()


def pytest_configure(config):
    config.addinivalue_line("markers", "sim_args(*args): extra simulator command-line args")
