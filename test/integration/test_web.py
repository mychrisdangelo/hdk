"""Browser onboarding over every link: the page, connect.md/connect.py from the Tidbyt (no repo), the browser
pairing + YES from the page reaching a parked Claude hook."""
import json, re, subprocess, sys, threading, time
from pathlib import Path

from simfixtures import ROOT, sim  # noqa: F401


def press_later(sim, button, delay=0.8):  # noqa: F811
    t = threading.Thread(target=lambda: (time.sleep(delay), sim.request("POST", "/api/v1/input",
                                                                         json.dumps({"button": button}).encode())))
    t.start()
    return t


def test_generated_assets_are_up_to_date():
    r = subprocess.run([sys.executable, str(ROOT / "tools" / "gen_web.py"), "--check"], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr or r.stdout


def test_page_and_connect_helpers_are_served(sim):  # noqa: F811
    st, html = sim.request("GET", "/", token=None)
    assert st == 200 and b"Connect this browser" in html and b"Add a computer" in html
    st, md = sim.request("GET", "/connect.md", token=None)
    assert st == 200 and b"connect.py" in md and b"TIDBYT/" not in md


def test_connect_py_from_the_tidbyt_pairs_and_writes_hooks(sim, tmp_path):  # noqa: F811
    st, py = sim.request("GET", "/connect.py", token=None)
    assert st == 200
    script = tmp_path / "connect.py"
    script.write_bytes(py)
    home = tmp_path / "home"
    (home / ".claude").mkdir(parents=True)
    (home / ".claude" / "settings.json").write_text(json.dumps({"permissions": {"allow": ["Bash(ls)"]}}))
    dry = subprocess.run([sys.executable, str(script), "--url", sim.base, "--scope", "user", "--home", str(home),
                          "--host", "mac-web"], capture_output=True, text=True, timeout=30)
    assert dry.returncode == 0 and "Dry run" in dry.stdout, dry.stderr
    t = press_later(sim, "cross")
    r = subprocess.run([sys.executable, str(script), "--url", sim.base, "--scope", "user", "--home", str(home),
                        "--host", "mac-web", "--yes", "--mcp"], capture_output=True, text=True, timeout=90)
    t.join()
    assert r.returncode == 0, r.stdout[-600:] + r.stderr[-600:]
    cfg = json.loads((home / ".claude" / "settings.json").read_text())
    assert cfg["permissions"] == {"allow": ["Bash(ls)"]}  # kept
    tok = re.search(r"X-Tidbyt-Token: ([0-9a-f]{32})", json.dumps(cfg)).group(1)
    assert tok not in r.stdout + r.stderr
    assert json.loads((home / ".claude.json").read_text())["mcpServers"]["tidbyt"]["url"] == sim.base + "/mcp"
    assert sim.request("GET", "/api/v1/state", token=tok)[0] == 200
    # the generated hook command really reaches the Tidbyt
    cmd = cfg["hooks"]["UserPromptSubmit"][0]["hooks"][0]["command"]
    body = json.dumps({"hook_event_name": "UserPromptSubmit", "session_id": "web-1", "cwd": "/x/webproj"})
    subprocess.run(["sh", "-c", cmd], input=body, text=True, timeout=10)
    st, home_json = sim.request("GET", "/api/v1/home", token=None)
    assert any(s["project"] == "webproj" and s["host"] == "mac-web" for s in json.loads(home_json)["sessions"])
    # remove
    rm = subprocess.run([sys.executable, str(script), "--scope", "user", "--home", str(home), "--remove", "--yes"],
                        capture_output=True, text=True, timeout=30)
    assert rm.returncode == 0 and "X-Tidbyt" not in (home / ".claude" / "settings.json").read_text()


def test_browser_pairs_then_answers_yes(sim):  # noqa: F811
    st, b = sim.request("POST", "/api/v1/pair", json.dumps({"name": "Browser MacIntel"}).encode(), token=None)
    assert st == 202
    pid = json.loads(b)["pair_id"]
    sim.request("POST", "/api/v1/input", json.dumps({"button": "cross"}).encode())  # ✕ on the controller
    tok = json.loads(sim.request("GET", f"/api/v1/pair/{pid}", token=None)[1])["token"]
    # Claude asks; the hook is parked until someone answers
    hook = {"hook_event_name": "PermissionRequest", "session_id": "s-web", "cwd": "/x/p", "tool_name": "Bash",
            "tool_input": {"command": "ls", "description": "List files"}}
    out = {}
    t = threading.Thread(target=lambda: out.update(r=sim.request("POST", "/hooks/decide", json.dumps(hook).encode(),
                                                                  host="mac-x", timeout=30)))
    t.start()
    seq = None
    for _ in range(50):
        p = json.loads(sim.request("GET", "/api/v1/state", token=tok)[1])["pending"]
        if p:
            seq = p[0]["seq"]
            break
        time.sleep(0.1)
    assert seq is not None
    st, _ = sim.request("POST", "/api/v1/answer", json.dumps({"seq": seq, "allow": True}).encode(), token=tok)
    assert st == 200
    t.join(10)
    assert out["r"][0] == 200 and b'"allow"' in out["r"][1]
