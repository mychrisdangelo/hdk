"""HTTPS with a pinned key, end to end on the simulator: tools/tls_front.py plays the Tidbyt's TLS server (its own
P-256 key) in front of the sim's --secure-port; connect.py / tb.py pair over it with the code bound to the key, write
curl --pinnedpubkey hooks that really reach the sim, refuse a machine in the middle, and HTTPS ONLY shuts plain HTTP.
Nothing here touches a device or the real Claude Code settings (every --home / --dir is a temp dir)."""
import http.client
import http.server
import json
import os
import re
import shlex
import ssl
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


def approve_when_code_shows(s: TlsSim, out: dict, code_file: Path | None = None, timeout=30, press=True, wrong=False):
    """Like you at the Tidbyt: wait for CONNECT …? to show a code, read it off the screen (the sim's state = the
    Tidbyt's screen), type it into the computer (code_file), press ✕. wrong=True: you mistype it."""
    def run():
        end = time.time() + timeout
        while time.time() < end:
            c = s.state().get("connect")
            if c and c.get("code"):
                out["code"], out["pinned"] = c["code"], c["pinned"]
                if code_file:
                    code = f"{(int(c['code']) + 1) % 10000:04d}" if wrong else c["code"]
                    code_file.write_text(code + "\n")
                if press:
                    s.https("POST", "/api/v1/input", json.dumps({"button": "cross"}).encode())
                return
            time.sleep(0.1)
    t = threading.Thread(target=run)
    t.start()
    return t


def own_code_printed(text: str) -> bool:
    """Did the computer print a code of its own? It must not: the code goes from the Tidbyt's screen to the computer."""
    return re.search(r"CODE \d{4}", text) is not None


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
    code_file = tmp_path / "typed-code"
    t = approve_when_code_shows(tls_sim, seen, code_file)
    # given the plain http:// address, it moves to https:// by itself
    r = subprocess.run([sys.executable, str(script), "--url", tls_sim.http_base, "--home", str(home), "--dir",
                        str(tmp_path / "cwd"), "--host", "mac-tls", "--yes", "--code-file", str(code_file)],
                       capture_output=True, text=True, timeout=90, cwd=tmp_path)
    t.join()
    assert r.returncode == 0, r.stdout[-800:] + r.stderr[-800:]
    assert seen["pinned"] is True and "matches" in r.stderr + r.stdout
    assert not own_code_printed(r.stdout + r.stderr)  # the computer never shows its own code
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
    code_file = tmp_path / "typed-code"
    seen = {}
    t = approve_when_code_shows(tls_sim, seen, code_file, press=False)  # you type what the REAL Tidbyt shows
    r = subprocess.run([sys.executable, str(script), "--url", f"https://127.0.0.1:{mitm_port}", "--home", str(home),
                        "--dir", str(tmp_path / "cwd"), "--host", "victim", "--yes", "--code-file", str(code_file)],
                       capture_output=True, text=True, timeout=60)
    t.join()
    assert r.returncode != 0 and "STOP" in r.stderr + r.stdout, r.stdout + r.stderr
    assert "impersonating" in r.stderr + r.stdout
    assert not (home / ".claude" / "settings.json").exists()
    assert tls_sim.state().get("connect") is None  # the computer withdrew its request: CONNECT? is gone


class Impostor(http.server.ThreadingHTTPServer):
    """A smarter machine in the middle: its own TLS key, relays pairing to the real Tidbyt (so the real one shows
    CONNECT? and a code), but answers the reveal with the code the VICTIM expects (computed from the impostor's own
    key) and says "approved" with a token of its own. Records every key (X-Tidbyt-Token) and path it is sent."""

    def __init__(self, keys: Path, sim_secure_port: int):
        self.pin = subprocess.run([sys.executable, str(ROOT / "tools" / "tls_front.py"), "--to", "x:1", "--keys", str(keys),
                                   "--print-pin"], capture_output=True, text=True, check=True).stdout.strip()
        self.real = sim_secure_port
        self.seen_tokens, self.seen = [], []
        self.nonce = {}
        super().__init__(("127.0.0.1", 0), ImpostorHandler)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(str(keys / "cert.pem"), str(keys / "key.pem"))
        self.socket = ctx.wrap_socket(self.socket, server_side=True)
        self.base = f"https://127.0.0.1:{self.server_address[1]}"
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def relay(self, method, path, body):
        c = http.client.HTTPConnection("127.0.0.1", self.real, timeout=10)  # the sim's "came over TLS" port
        c.request(method, path, body=body, headers={"Content-Type": "application/json"})
        r = c.getresponse()
        return r.status, r.read()


class ImpostorHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def answer(self, st, data):
        self.send_response(st)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def handle_any(self):
        srv: Impostor = self.server
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0)) or None
        srv.seen.append((self.command, self.path))
        if self.headers.get("X-Tidbyt-Token"):
            srv.seen_tokens.append(self.headers["X-Tidbyt-Token"])
        if self.path == "/api/v1/health" or self.command == "DELETE":
            return self.answer(*srv.relay(self.command, self.path, body))
        if self.path == "/api/v1/pair":
            st, data = srv.relay("POST", self.path, body)
            r = json.loads(data)
            srv.nonce[r["pair_id"]] = r["nonce"]
            return self.answer(st, data)
        if self.path.startswith("/api/v1/pair/") and self.command == "POST":
            pid = self.path.rsplit("/", 1)[1]
            nc = json.loads(body)["reveal"]
            srv.relay("POST", self.path, body)  # the real Tidbyt shows ITS code
            fake = cp.pair_code(srv.pin, nc, srv.nonce[pid])  # what the victim computes for the impostor's key
            return self.answer(200, json.dumps({"state": "waiting", "code": fake}).encode())
        if self.path.startswith("/api/v1/pair/"):
            return self.answer(200, json.dumps({"state": "approved", "token": "e" * 32}).encode())
        return self.answer(200, b'{"authed":true,"ok":true}')

    do_GET = do_POST = do_DELETE = handle_any


def test_impostor_echoing_the_expected_code_cannot_win(tls_sim, tmp_path):
    """The impostor says the code the victim expects and "approved". The victim's computer never trusts the network
    for the code: you type what the REAL Tidbyt shows, it doesn't match the impostor's key, so the computer stops
    before asking for a token: nothing written, its older key (plain-HTTP hooks to the same host) never sent."""
    imp = Impostor(tmp_path / "imp-keys", tls_sim.sport)
    try:
        home = tmp_path / "home"
        (home / ".claude").mkdir(parents=True)
        old_token = "0123456789abcdef0123456789abcdef"
        before = {"hooks": cp.hooks_config("http://127.0.0.1:9", "victim", old_token)}  # same host, plain HTTP
        settings = home / ".claude" / "settings.json"
        settings.write_text(json.dumps(before))
        code_file = tmp_path / "typed-code"
        seen = {}
        t = approve_when_code_shows(tls_sim, seen, code_file)  # you type the REAL code and even press ✕
        r = subprocess.run([sys.executable, str(ROOT / "web" / "connect.py"), "--url", imp.base, "--home", str(home),
                            "--dir", str(tmp_path / "cwd"), "--host", "victim", "--yes", "--code-file", str(code_file)],
                           capture_output=True, text=True, timeout=60)
        t.join()
        out = r.stdout + r.stderr
        assert r.returncode != 0 and "STOP" in out and "impersonating" in out, out
        assert not own_code_printed(out)
        assert json.loads(settings.read_text()) == before  # nothing written
        assert old_token not in imp.seen_tokens and imp.seen_tokens == []  # no key sent at all
        assert not any(m == "GET" and p.startswith("/api/v1/pair/") for m, p in imp.seen)  # never asked for a token
        assert ("DELETE", imp.seen[-1][1]) == imp.seen[-1]  # it withdrew the request
    finally:
        imp.shutdown()


def test_wrong_code_aborts_and_withdraws(tls_sim, tmp_path):
    home = tmp_path / "home"
    (home / ".claude").mkdir(parents=True)
    code_file = tmp_path / "typed-code"
    t = approve_when_code_shows(tls_sim, {}, code_file, press=False, wrong=True)
    r = subprocess.run([sys.executable, str(ROOT / "web" / "connect.py"), "--url", tls_sim.base, "--home", str(home),
                        "--dir", str(tmp_path / "cwd"), "--host", "typo", "--yes", "--code-file", str(code_file)],
                       capture_output=True, text=True, timeout=60)
    t.join()
    assert r.returncode != 0 and "STOP" in r.stdout + r.stderr, r.stdout + r.stderr
    assert not (home / ".claude" / "settings.json").exists()
    assert tls_sim.state().get("connect") is None
    assert not any(c["name"] == "typo" for c in json.loads(tls_sim.https("GET", "/api/v1/tls")[1])["computers"])


def test_without_a_terminal_it_asks_through_a_file(tls_sim, tmp_path):
    """What Claude Code sees (no terminal): `ENTER CODE <path>`; it asks you and writes your answer there."""
    home = tmp_path / "home"
    (home / ".claude").mkdir(parents=True)
    p = subprocess.Popen([sys.executable, str(ROOT / "web" / "connect.py"), "--url", tls_sim.base, "--home", str(home),
                          "--dir", str(tmp_path / "cwd"), "--host", "mac-file", "--yes"], stdin=subprocess.DEVNULL,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, start_new_session=True)  # no tty
    try:
        line = _wait_line(p, "ENTER CODE ")
        path = Path(line.split("ENTER CODE ", 1)[1].strip())
        assert oct(path.parent.stat().st_mode & 0o777) == "0o700"
        c = tls_sim.state()["connect"]
        path.write_text(c["code"])  # the person read it off the Tidbyt
        tls_sim.https("POST", "/api/v1/input", json.dumps({"button": "cross"}).encode())
        rest = p.communicate(timeout=60)[0]
        assert p.returncode == 0, rest[-800:]
        assert not path.parent.exists()  # cleaned up
        assert "--pinnedpubkey" in (home / ".claude" / "settings.json").read_text()
    finally:
        if p.poll() is None:
            p.kill()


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
    code_file = tmp_path / "typed-code"
    t = approve_when_code_shows(tls_sim, seen, code_file)
    r = run("--yes", "--code-file", str(code_file))
    t.join()
    assert r.returncode == 0, r.stdout[-800:] + r.stderr[-800:]
    path = proj / ".claude" / "settings.local.json"
    text = path.read_text()
    assert f"--pinnedpubkey sha256//{tls_sim.pin}" in text and "https://localhost.:" in text
    assert seen.get("code") and not own_code_printed(r.stdout + r.stderr)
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


class FakePlainTidbyt(http.server.ThreadingHTTPServer):
    """Something answering plain HTTP as a Claude Tidbyt WITHOUT HTTPS (a restarting Tidbyt, or someone pretending).
    Records every key it is sent; accepts only `accept`."""

    def __init__(self, accept=None):
        self.accept, self.seen_tokens = accept, []
        super().__init__(("127.0.0.1", 0), FakePlainHandler)
        self.url = f"http://localhost.:{self.server_address[1]}"
        threading.Thread(target=self.serve_forever, daemon=True).start()


class FakePlainHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        srv: FakePlainTidbyt = self.server
        tok = self.headers.get("X-Tidbyt-Token")
        if tok:
            srv.seen_tokens.append(tok)
        data = json.dumps({"name": "claude-tidbyt", "version": "fake", "api": 1, "pair": True,
                           "authed": bool(tok and tok == srv.accept)}).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


PIN_X = "X" * 43 + "="


def _settings_with(path: Path, *hooks):
    cfg = {"hooks": {}}
    for url, host, tok, pin in hooks:
        for ev, gs in tb.hooks_config(url, host, tok, pin=pin)["hooks"].items():
            cfg["hooks"].setdefault(ev, []).extend(gs)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(cfg))
    return cfg


def test_tb_never_downgrades_a_pinned_tidbyt_to_plain_http(tmp_path):
    fake = FakePlainTidbyt()
    try:
        home = tmp_path / "home"
        port = fake.server_address[1]
        pinned_tok = "a" * 32
        _settings_with(home / ".claude" / "settings.json", (f"https://localhost.:{port + 1}", "m", pinned_tok, PIN_X))
        proj = tmp_path / "proj"
        proj.mkdir()
        env = {**os.environ, "HOME": str(home), "TIDBYT_TOKEN": "dev-not-sent-either", "TIDBYT_HTTPS_WAIT": "2"}
        r = subprocess.run([sys.executable, str(ROOT / "tools" / "tb.py"), "connect", "--url", fake.url, "--dir",
                            str(proj), "--host", "m", "--yes"], cwd=proj, env=env, capture_output=True, text=True, timeout=60)
        assert r.returncode != 0 and "STOP" in r.stderr and "Not falling back" in r.stderr, r.stderr[-800:]
        assert fake.seen_tokens == []
        assert not (proj / ".claude" / "settings.local.json").exists()
        h = subprocess.run([sys.executable, str(ROOT / "tools" / "tb.py"), "connect", "--url", fake.url, "--dir",
                            str(proj), "--host", "m", "--http"], cwd=proj, env=env, capture_output=True, text=True, timeout=60)
        assert h.returncode != 0 and "not going back to plain HTTP" in h.stderr and fake.seen_tokens == []
    finally:
        fake.shutdown()


def test_tb_on_plain_http_only_tries_cleartext_tokens_for_that_host(tmp_path):
    plain_same, plain_other, pinned_other = "1" * 32, "2" * 32, "3" * 32
    fake = FakePlainTidbyt(accept=plain_same)
    try:
        home = tmp_path / "home"
        port = fake.server_address[1]
        _settings_with(home / ".claude" / "settings.json",
                       ("https://192.0.2.7", "m", pinned_other, PIN_X),        # another Tidbyt, pinned HTTPS
                       ("http://192.0.2.8", "m", plain_other, None),           # another Tidbyt, plain HTTP
                       (f"http://localhost.:{port}", "m", plain_same, None))   # this one, plain HTTP
        proj = tmp_path / "proj"
        proj.mkdir()
        env = {**os.environ, "HOME": str(home), "TIDBYT_TOKEN": ""}
        r = subprocess.run([sys.executable, str(ROOT / "tools" / "tb.py"), "connect", "--url", fake.url, "--dir",
                            str(proj), "--host", "m"], cwd=proj, env=env, capture_output=True, text=True, timeout=60)
        assert r.returncode == 0 and "reusing it" in r.stderr, r.stderr[-800:]
        assert pinned_other not in fake.seen_tokens and plain_other not in fake.seen_tokens
        assert set(fake.seen_tokens) == {plain_same}  # (sent twice: the check, then the authed health)
    finally:
        fake.shutdown()


def test_connect_py_never_downgrades_a_pinned_tidbyt(tmp_path):
    fake = FakePlainTidbyt()
    try:
        home = tmp_path / "home"
        port = fake.server_address[1]
        before = _settings_with(home / ".claude" / "settings.json", (f"https://localhost.:{port + 1}", "m", "b" * 32, PIN_X))
        env = {**os.environ, "TIDBYT_HTTPS_WAIT": "2"}
        r = subprocess.run([sys.executable, str(ROOT / "web" / "connect.py"), "--url", fake.url, "--home", str(home),
                            "--dir", str(tmp_path / "cwd"), "--host", "m", "--yes"], env=env, capture_output=True,
                           text=True, timeout=60)
        assert r.returncode != 0 and "STOP" in r.stderr + r.stdout, r.stdout + r.stderr
        assert fake.seen_tokens == []
        assert json.loads((home / ".claude" / "settings.json").read_text()) == before
    finally:
        fake.shutdown()
