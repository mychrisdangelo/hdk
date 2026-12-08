"""Which Tidbyt, and how it is reached — over every link: direct (plain simulator, no WiFi in the build), tether
(the USB bridge: USB only), wifi (WiFi up, token). Plus the page's setup / teardown helpers: connect.py --dry-run
writes nothing, --status tells the truth before and after install and remove. WiFi on/off from the Tidbyt's own
menu, never from the LAN."""
import json
import subprocess
import sys
import threading
import time

from simfixtures import sim  # noqa: F401


def home(sim):  # noqa: F811
    st, b = sim.request("GET", "/api/v1/home", token=None)
    assert st == 200
    return json.loads(b)


def test_home_and_health_say_which_tidbyt_and_which_mode(sim):  # noqa: F811
    if sim.kind.startswith("device"):
        h = home(sim)
        assert h["unit"]["name"].startswith("TIDBYT ") and h["mode"]["id"] in ("wifi", "usb", "setup")
        return
    h = home(sim)
    assert h["unit"]["name"] == "TIDBYT SIM0"
    want = {"direct": ("none", "network"), "tether": ("usb", "usb"), "wifi": ("wifi", "network")}[sim.kind]
    assert (h["mode"]["id"], h["via"]) == want, h
    if sim.kind == "wifi":
        assert h["url"] == "http://claude-tidbyt-sim0.local"  # hooks use the unit's own name
        assert h["unit"]["alias"] == "claude-tidbyt.local"
        assert "open to computers on this network" in h["mode"]["detail"]
    elif sim.kind == "tether":
        assert h["url"] == "" and h["mode"]["title"] == "USB only"  # nobody else can reach it
        assert "bridge" in h["mode"]["detail"]
    health = json.loads(sim.request("GET", "/api/v1/health", token=None)[1])
    assert health["unit"] == "TIDBYT SIM0"


def test_page_has_every_section_and_mode_text(sim):  # noqa: F811
    st, html = sim.request("GET", "/", token=None)
    assert st == 200
    for s in (b"id=s-computers", b"id=s-add", b"id=s-remove", b"id=s-check", b"id=s-you", b"id=s-more",
              b"--dry-run", b"--remove --yes", b"--status", b"USB only.", b"USB bridge", b"What happens when you run it", b"second place to answer",
              b"id=s-sessions", b"/api/v1/name", b"no name (automatic)", b"/api/v1/names", b"Suggest"):
        assert s in html, s
    assert b'href="#/admin"' not in html  # one page, no tabs


def open_network(sim):  # noqa: F811
    sim.press("ps")
    for _ in range(30):
        if sim.state().get("menu_row") == "network":
            break
        sim.press("down")
    sim.press("cross")
    assert sim.state()["menu_path"] == ["home", "network"]


def select(sim, row):  # noqa: F811
    for _ in range(8):
        if sim.state().get("menu_row") == row:
            return
        sim.press("down")
    raise AssertionError(f"no row {row}: {sim.state()}")


def test_wifi_off_and_on_from_the_tidbyt_menu(sim):  # noqa: F811
    if sim.kind != "wifi":
        import pytest
        pytest.skip("needs the WiFi-up simulator")
    open_network(sim)
    select(sim, "net:wifi")
    sim.press("cross")  # WIFI OFF
    h = home(sim)
    assert h["mode"]["id"] == "usb" and h["wifi"]["on"] is False and h["url"] == ""
    assert "WiFi is off" in h["mode"]["detail"]
    sim.press("cross")  # WIFI ON
    h = home(sim)
    assert h["mode"]["id"] == "wifi" and h["wifi"]["on"] is True
    # the LAN can't change WiFi, token or not
    assert sim.request("POST", "/api/v1/wifi", json.dumps({"ssid": "Evil", "password": "12345678"}).encode())[0] == 403


def test_forget_wifi_on_the_tidbyt_leaves_usb_only(sim):  # noqa: F811
    if sim.kind != "wifi":
        import pytest
        pytest.skip("needs the WiFi-up simulator")
    open_network(sim)
    select(sim, "net:forget")
    sim.press("cross")
    s = sim.state()
    assert s["menu_path"] == ["home", "network", "forget"] and s["menu_row"] == "forget:no"
    sim.press("down")
    sim.press("cross")  # YES
    h = home(sim)
    assert h["mode"]["id"] == "usb" and h["wifi"]["ssid"] == "" and "no WiFi set up" in h["mode"]["detail"]


# ---------------------------------------------------------------- connect.py: dry run, status, install, remove

def script(sim, tmp_path):  # noqa: F811
    st, py = sim.request("GET", "/connect.py", token=None)
    assert st == 200
    f = tmp_path / "connect.py"
    f.write_bytes(py)
    home_dir = tmp_path / "home"
    (home_dir / ".claude").mkdir(parents=True)
    settings = home_dir / ".claude" / "settings.json"
    settings.write_text(json.dumps({"permissions": {"allow": ["Bash(ls)"]}}))
    (tmp_path / "cwd").mkdir()

    def run(*args, timeout=60):
        return subprocess.run([sys.executable, str(f), "--url", sim.base, "--home", str(home_dir),
                               "--dir", str(tmp_path / "cwd"), "--host", "mac-modes", *args],
                              capture_output=True, text=True, cwd=tmp_path / "cwd", timeout=timeout)
    return run, settings


def snapshot(root):
    return {str(p): p.read_bytes() for p in sorted(root.rglob("*")) if p.is_file()}


def test_dry_run_shows_the_diff_and_writes_nothing(sim, tmp_path):  # noqa: F811
    if sim.kind.startswith("device"):
        import pytest
        pytest.skip("pairs a computer")
    run, settings = script(sim, tmp_path)
    before = snapshot(tmp_path)
    r = run("--dry-run", "--yes")  # --dry-run wins over --yes
    assert r.returncode == 0, r.stdout + r.stderr
    assert snapshot(tmp_path) == before, "dry run must not write anything"
    assert "+++ " in r.stdout and "KEY-HIDDEN" in r.stdout and "PermissionRequest" in r.stdout
    assert "Dry run" in r.stdout and "nothing paired" in r.stdout
    assert "+  \"hooks\": {" in r.stdout  # added lines are marked +
    assert not list(tmp_path.rglob("*.bak-tidbyt"))
    # nothing asked the Tidbyt: a pairing request now is not "busy"
    st, _ = sim.request("POST", "/api/v1/pair", json.dumps({"name": "after-dry-run"}).encode(), token=None)
    assert st == 202
    sim.press("circle")  # refuse it again


def test_status_before_and_after_install_and_remove(sim, tmp_path):  # noqa: F811
    if sim.kind.startswith("device"):
        import pytest
        pytest.skip("pairs a computer")
    run, settings = script(sim, tmp_path)
    before = snapshot(tmp_path)
    r = run("--status")
    assert r.returncode == 0 and "none: this computer is not connected" in r.stdout, r.stdout + r.stderr
    assert snapshot(tmp_path) == before  # read-only
    t = threading.Thread(target=lambda: (time.sleep(0.8), sim.press("cross")))
    t.start()
    r = run("--yes", timeout=90)
    t.join()
    assert r.returncode == 0, r.stdout[-500:] + r.stderr[-500:]
    r = run("--status")
    assert str(settings) in r.stdout and sim.base in r.stdout, r.stdout
    assert "TIDBYT SIM0 answers, knows this computer" in r.stdout
    assert "X-Tidbyt-Token" not in r.stdout and not any(len(w) == 32 and w.isalnum() for w in r.stdout.split())
    rm = run("--remove", "--yes")
    assert rm.returncode == 0, rm.stdout + rm.stderr
    r = run("--status")
    assert "none: this computer is not connected" in r.stdout, r.stdout


def test_status_reports_a_tidbyt_that_is_gone(tmp_path):
    home_dir = tmp_path / "home"
    (home_dir / ".claude").mkdir(parents=True)
    cmd = ("curl -sf -m 5 -X POST -H 'Content-Type: application/json' -H 'X-Tidbyt-Host: mac' "
           "-H 'X-Tidbyt-Token: 0123456789abcdef0123456789abcdef' --data-binary @- http://127.0.0.1:9/hooks || true")
    (home_dir / ".claude" / "settings.json").write_text(json.dumps(
        {"hooks": {"Stop": [{"hooks": [{"type": "command", "command": cmd}]}]}}))
    from simfixtures import ROOT
    r = subprocess.run([sys.executable, str(ROOT / "web" / "connect.py"), "--status", "--home", str(home_dir),
                        "--dir", str(tmp_path)], capture_output=True, text=True, cwd=tmp_path, timeout=30)
    assert r.returncode == 0 and "not reachable" in r.stdout and "0123456789abcdef" not in r.stdout, r.stdout + r.stderr
