"""HTTPS with a pinned key, end to end on the simulator: tools/tls_front.py plays the Tidbyt's TLS server (its own
P-256 key) in front of the sim's --secure-port; connect.py / tb.py pair over it with the code bound to the key, write
curl --pinnedpubkey hooks that really reach the sim, refuse a machine in the middle, and HTTPS ONLY shuts plain HTTP.
Nothing here touches a device or the real Claude Code settings (every --home / --dir is a temp dir)."""
import json
import os
import re
import shlex
import subprocess
import sys
import threading
import time
import urllib.request
from pathlib import Path

import pytest

from simfixtures import FIXTURES, ROOT, SIM, _wait_line, free_port

sys.path.insert(0, str(ROOT / "tools"))
import tb  # noqa: E402

DEV = "https-dev-token"
cp = tb.connect_py()


class TlsSim:
    """The sim on plain HTTP (http_base, like the device's :80) and behind a TLS front (base, like :443)."""

    def __init__(self, tmp: Path, https_only=False, keys: Path | None = None):
        self.keys = keys or tmp / "keys"
        self.procs = []
        self.log = open(tmp / "tls-sim.log", "w")
        pin = subprocess.run([sys.executable, str(ROOT / "tools" / "tls_front.py"), "--to", "x:1", "--keys", str(self.keys),
                              "--print-pin"], capture_output=True, text=True, check=True).stdout.strip()
        self.pin = pin
        port, sport, fport = free_port(), free_port(), free_port()
        args = [str(SIM), "--port", str(port), "--token", DEV, "--wifi", "--secure-port", str(sport), "--tls-port",
                str(fport), "--tls-pin", pin] + (["--https-only"] if https_only else [])
        self.sim = subprocess.Popen(args, cwd=ROOT, stdout=subprocess.PIPE, stderr=self.log, text=True)
        self.procs.append(self.sim)
        _wait_line(self.sim, "sim ready")
        self.front = self.start_front(fport, sport, self.keys)
        self.http_base = f"http://127.0.0.1:{port}"
        self.base = f"https://127.0.0.1:{fport}"
        self.sport = sport

    def start_front(self, fport, sport, keys):
        f = subprocess.Popen([sys.executable, str(ROOT / "tools" / "tls_front.py"), "--listen", f"127.0.0.1:{fport}",
                              "--to", f"127.0.0.1:{sport}", "--keys", str(keys)],
                             cwd=ROOT, stdout=subprocess.PIPE, stderr=self.log, text=True)
        self.procs.append(f)
        line = _wait_line(f, "tls front ready")
        assert " pin " in line
        return f

    def https(self, method, path, body=None, token=DEV, pin="default"):
        hdr = {"Content-Type": "application/json"}
        if token:
            hdr["X-Tidbyt-Token"] = token
        st, data, _ = cp.pinned_request(self.base + path, self.pin if pin == "default" else pin, method, body, hdr)
        return st, data

    def http(self, method, path, body=None, token=DEV):
        req = urllib.request.Request(self.http_base + path, data=body, method=method,
                                     headers={"Content-Type": "application/json", **({"X-Tidbyt-Token": token} if token else {})})
        try:
            with urllib.request.urlopen(req, timeout=10) as r:
                return r.status, r.read()
        except urllib.error.HTTPError as e:
            return e.code, e.read()

    def state(self):
        st, data = self.https("GET", "/api/v1/state")
        assert st == 200
        return json.loads(data)

    def close(self):
        for p in reversed(self.procs):
            p.terminate()
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                p.kill()
        self.log.close()


@pytest.fixture
def tls_sim(tmp_path):
    s = TlsSim(tmp_path)
    yield s
    s.close()


def approve_when_code_shows(s: TlsSim, out: dict, timeout=30):
    """Like you at the Tidbyt: wait for CONNECT …? to show a code, note it, press ✕."""
    def run():
        end = time.time() + timeout
        while time.time() < end:
            c = s.state().get("connect")
            if c and c.get("code"):
                out["code"], out["pinned"] = c["code"], c["pinned"]
                s.https("POST", "/api/v1/input", json.dumps({"button": "cross"}).encode())
                return
            time.sleep(0.1)
    t = threading.Thread(target=run)
    t.start()
    return t


def test_front_serves_the_pinned_key_and_curl_checks_it(tls_sim):
    st, data = tls_sim.https("GET", "/api/v1/health", token=None)
    h = json.loads(data)
    assert st == 200 and h["https"] and h["pinned_pair"] is True
    ok = subprocess.run(["curl", "-sf", "-k", "--pinnedpubkey", f"sha256//{tls_sim.pin}", tls_sim.base + "/api/v1/health"],
                        capture_output=True, timeout=10)
    assert ok.returncode == 0 and b"claude-tidbyt" in ok.stdout
    bad = subprocess.run(["curl", "-sf", "-k", "--pinnedpubkey", "sha256//" + "A" * 43 + "=",
                          "-H", "X-Tidbyt-Token: must-not-arrive", tls_sim.base + "/api/v1/health"], capture_output=True, timeout=10)
    assert bad.returncode == 90 and not bad.stdout  # CURLE_SSL_PINNEDPUBKEYNOTMATCH: nothing sent, nothing read
    with pytest.raises(cp.PinMismatch):
        cp.pinned_request(tls_sim.base + "/api/v1/health", "B" * 43 + "=")


def test_connect_py_pairs_over_https_and_writes_pinned_hooks(tls_sim, tmp_path):
    st, py = tls_sim.http("GET", "/connect.py", token=None)
    assert st == 200
    script = tmp_path / "connect.py"
    script.write_bytes(py)
    home = tmp_path / "home"
    (home / ".claude").mkdir(parents=True)
    seen = {}
    t = approve_when_code_shows(tls_sim, seen)
    # given the plain http:// address, it moves to https:// by itself
    r = subprocess.run([sys.executable, str(script), "--url", tls_sim.http_base, "--home", str(home), "--dir",
                        str(tmp_path / "cwd"), "--host", "mac-tls", "--yes"], capture_output=True, text=True, timeout=90,
                       cwd=tmp_path)
    t.join()
    assert r.returncode == 0, r.stdout[-800:] + r.stderr[-800:]
    assert seen["pinned"] is True and f"CODE {seen['code']}" in r.stdout  # the computer and the Tidbyt agree
    cfg = json.loads((home / ".claude" / "settings.json").read_text())
    text = json.dumps(cfg)
    tok = re.search(r"X-Tidbyt-Token: ([0-9a-f]{32})", text).group(1)
    assert tok not in r.stdout + r.stderr
    assert tls_sim.base + "/hooks" in text and f"--pinnedpubkey sha256//{tls_sim.pin}" in text
    assert "http://" not in text
    assert cfg["hooks"] == tb.hooks_config(tls_sim.base, "mac-tls", tok, pin=tls_sim.pin)["hooks"]  # same as tb.py
    # a generated hook really reaches the sim, over TLS, with the pin checked
    cmd = cfg["hooks"]["UserPromptSubmit"][0]["hooks"][0]["command"]
    body = json.dumps({"hook_event_name": "UserPromptSubmit", "session_id": "tls-1", "cwd": "/x/tlsproj"})
    subprocess.run(["sh", "-c", cmd], input=body, text=True, timeout=15)
    home_d = json.loads(tls_sim.https("GET", "/api/v1/home", token=None)[1])
    assert any(s["project"] == "tlsproj" and s["host"] == "mac-tls" for s in home_d["sessions"])
    info = json.loads(tls_sim.https("GET", "/api/v1/tls", token=tok)[1])
    assert info["pin"] == tls_sim.pin and info["still_http"] == []
    assert {"name": "mac-tls", "link": "https"} in info["computers"]
    # the same hook pinned to another key: silent, and nothing arrives
    wrong = cmd.replace(tls_sim.pin, "C" * 43 + "=")
    body2 = json.dumps({"hook_event_name": "UserPromptSubmit", "session_id": "tls-2", "cwd": "/x/neverproj"})
    w = subprocess.run(["sh", "-c", wrong], input=body2, text=True, capture_output=True, timeout=15)
    assert w.returncode == 0 and not w.stdout and not w.stderr  # `|| true`: Claude Code never notices
    home_d = json.loads(tls_sim.https("GET", "/api/v1/home", token=None)[1])
    assert not any(s["project"] == "neverproj" for s in home_d["sessions"])
    # --status checks it over the pinned link; --remove forgets it over the pinned link
    stt = subprocess.run([sys.executable, str(script), "--status", "--home", str(home), "--dir", str(tmp_path / "cwd")],
                         capture_output=True, text=True, timeout=30)
    assert "knows this computer (HTTPS, key pinned)" in stt.stdout, stt.stdout + stt.stderr
    rm = subprocess.run([sys.executable, str(script), "--remove", "--yes", "--home", str(home), "--dir", str(tmp_path / "cwd")],
                        capture_output=True, text=True, timeout=30)
    assert rm.returncode == 0 and "forgot this computer" in rm.stderr, rm.stdout + rm.stderr
    assert tls_sim.https("GET", "/api/v1/state", token=tok)[0] == 401


def test_machine_in_the_middle_is_caught(tls_sim, tmp_path):
    """Another TLS front with ITS OWN key, forwarding to the same sim (what an attacker on the WiFi would run): the
    Tidbyt's code is bound to the real key, the computer's to the attacker's, so connect.py stops and writes nothing."""
    mitm_port = free_port()
    tls_sim.start_front(mitm_port, tls_sim.sport, tmp_path / "attacker-keys")
    script = ROOT / "web" / "connect.py"
    home = tmp_path / "home"
    (home / ".claude").mkdir(parents=True)
    r = subprocess.run([sys.executable, str(script), "--url", f"https://127.0.0.1:{mitm_port}", "--home", str(home),
                        "--dir", str(tmp_path / "cwd"), "--host", "victim", "--yes"], capture_output=True, text=True, timeout=60)
    assert r.returncode != 0 and "STOP" in r.stderr + r.stdout, r.stdout + r.stderr
    assert not (home / ".claude" / "settings.json").exists()
    c = tls_sim.state().get("connect")  # the Tidbyt still waits; its code is not the one the victim computed
    assert c and c["pinned"] and c["code"]
    tls_sim.https("POST", "/api/v1/input", json.dumps({"button": "circle"}).encode())  # ○: you say no on the Tidbyt


def test_tb_connect_pairs_pinned_and_reuses_only_with_the_same_key(tls_sim, tmp_path):
    env = {**os.environ, "HOME": str(tmp_path / "home"), "TIDBYT_TOKEN": "not-this-one"}
    (tmp_path / "home" / ".claude").mkdir(parents=True)
    proj = tmp_path / "proj"
    proj.mkdir()
    url = tls_sim.http_base.replace("127.0.0.1", "localhost.")  # not "local": the WiFi path
    run = lambda *a: subprocess.run([sys.executable, str(ROOT / "tools" / "tb.py"), "connect", "--url", url,
                                     "--dir", str(proj), "--host", "mac-tb", *a], cwd=proj, env=env,
                                    capture_output=True, text=True, timeout=90)
    seen = {}
    t = approve_when_code_shows(tls_sim, seen)
    r = run("--yes")
    t.join()
    assert r.returncode == 0, r.stdout[-800:] + r.stderr[-800:]
    path = proj / ".claude" / "settings.local.json"
    text = path.read_text()
    assert f"--pinnedpubkey sha256//{tls_sim.pin}" in text and "https://localhost.:" in text
    assert seen.get("code") and f"CODE {seen['code']}" in r.stdout
    # again: the hooks' pin still matches the Tidbyt's key → the token is reused, no pairing
    again = run("--yes")
    assert again.returncode == 0 and "reusing it" in again.stderr, again.stderr[-600:]


def test_https_only_shuts_plain_http(tmp_path):
    s = TlsSim(tmp_path)
    try:
        assert s.http("GET", "/api/v1/state")[0] == 200  # migration: both work
        st, body = s.https("POST", "/api/v1/tls", json.dumps({"https_only": True}).encode())
        assert st == 200 and json.loads(body)["https_only"] is True
        st, body = s.http("GET", "/api/v1/state")
        assert st == 403 and b"HTTPS only" in body
        st, page = s.http("GET", "/", token=None)
        assert st == 200 and b"https://" in page and b"Claude Tidbyt" in page
        st, h = s.http("GET", "/api/v1/health")
        assert st == 200 and json.loads(h)["authed"] is False  # are-you-there only, even with a key
        fx = (FIXTURES / "session_start.json").read_bytes()
        assert s.http("POST", "/hooks", fx)[0] == 403
        assert s.https("POST", "/hooks", fx)[0] == 200
        assert s.https("GET", "/api/v1/state")[0] == 200
        st, body = s.https("POST", "/api/v1/tls", json.dumps({"https_only": False}).encode())
        assert st == 200 and s.http("GET", "/api/v1/state")[0] == 200
    finally:
        s.close()


def test_rotation_api_asks_for_confirmation(tls_sim):
    assert tls_sim.https("POST", "/api/v1/tls/rotate", b"{}")[0] == 400
    assert tls_sim.https("POST", "/api/v1/tls/rotate", b'{"confirm":"rotate"}', token=None)[0] == 401
    assert tls_sim.https("POST", "/api/v1/tls/rotate", b'{"confirm":"rotate"}')[0] == 202


def test_hooks_for_https_need_a_pin_and_allow_the_handshake():
    with pytest.raises(ValueError):
        tb.hooks_config("https://claude-tidbyt.local", "m", "t")
    pin = "D" * 43 + "="
    cfg = tb.hooks_config("https://claude-tidbyt.local/", "m", "t", pin=pin)
    sys.path.insert(0, str(ROOT / "web"))
    import connect  # noqa: E402
    assert connect.hooks_config("https://claude-tidbyt.local", "m", "t", pin=pin) == cfg["hooks"]
    for groups in cfg["hooks"].values():
        for g in groups:
            for h in g["hooks"]:
                c = h["command"]
                curl = c[c.index("curl -sf "):]
                argv = shlex.split(curl[: curl.index(" || true") if " || true" in curl else curl.index(") && ")])
                assert argv[1:5] == ["-sf", "-k", "--pinnedpubkey", f"sha256//{pin}"]
                ct = int(argv[argv.index("--connect-timeout") + 1])
                assert ct == (4 if argv[-1].endswith("/hooks/decide") else 2)  # room for the ESP32's handshake
                assert argv[-1].startswith("https://claude-tidbyt.local/hooks")
                assert tb.hook_pin(h) == pin
