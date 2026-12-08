"""Controller-approved pairing, end to end: `tb.py connect --pair` asks the Tidbyt, ✕ on the controller
approves, the computer gets its own token written into its hooks (never printed)."""
import json, re, subprocess, sys, threading, time
from pathlib import Path

from simfixtures import ROOT, sim  # noqa: F401

TB = ROOT / "tools" / "tb.py"


def press_when_asked(sim, button, delay=0.6):  # noqa: F811
    def run():
        time.sleep(delay)
        sim.request("POST", "/api/v1/input", json.dumps({"button": button}).encode())
    t = threading.Thread(target=run, daemon=True)
    t.start()
    return t


def test_connect_pair_approved_on_controller(sim, tmp_path):  # noqa: F811
    t = press_when_asked(sim, "cross")
    r = subprocess.run([sys.executable, str(TB), "connect", "--pair", "--url", sim.base, "--dir", str(tmp_path),
                        "--host", "mac-pair", "--yes"], capture_output=True, text=True, timeout=90)
    t.join()
    assert r.returncode == 0, r.stdout[-800:] + r.stderr[-800:]
    assert "CONNECT MAC-PAIR?" in r.stdout and "CODE" in r.stdout
    text = (tmp_path / ".claude" / "settings.local.json").read_text()
    tok = re.search(r"X-Tidbyt-Token: ([0-9a-f]{32})", text).group(1)
    assert tok != sim.token
    assert tok not in r.stdout + r.stderr  # never printed
    st, _ = sim.request("GET", "/api/v1/state", token=tok)
    assert st == 200
    st, page = sim.request("GET", "/status", token=None)
    assert b"mac-pair" in page and tok.encode() not in page


def test_connect_pair_refused_on_controller(sim, tmp_path):  # noqa: F811
    t = press_when_asked(sim, "circle")
    r = subprocess.run([sys.executable, str(TB), "connect", "--pair", "--url", sim.base, "--dir", str(tmp_path),
                        "--host", "mac-no", "--yes"], capture_output=True, text=True, timeout=90)
    t.join()
    assert r.returncode != 0 and "denied" in (r.stdout + r.stderr)
    assert not (tmp_path / ".claude" / "settings.local.json").exists()
