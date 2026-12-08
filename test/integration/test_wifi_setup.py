"""WiFi setup page (§4c) against the simulator: --setup boots with no WiFi saved, --setup-port is the Tidbyt's own
setup network. Checks what the page does, and that the LAN can neither read nor change the WiFi."""
import json
import subprocess
import time
import urllib.error
import urllib.request

import pytest

from simfixtures import ROOT, SIM, free_port

TOKEN = "lan-token"


@pytest.fixture
def setup_sim():
    port, sport = free_port(), free_port()
    log = open(ROOT / "logs" / "sim-test-wifi-setup.log", "w")
    p = subprocess.Popen([str(SIM), "--port", str(port), "--setup", "--setup-port", str(sport), "--token", TOKEN],
                         cwd=ROOT, stdout=subprocess.PIPE, stderr=log, text=True)
    assert p.stdout.readline().startswith("sim ready")
    yield f"http://127.0.0.1:{port}", f"http://127.0.0.1:{sport}"
    p.terminate()
    p.wait(timeout=5)
    log.close()


def call(url, method="GET", body=None, token=None):
    req = urllib.request.Request(url, method=method, data=json.dumps(body).encode() if body is not None else None,
                                 headers={"Content-Type": "application/json", **({"X-Tidbyt-Token": token} if token else {})})
    try:
        with urllib.request.urlopen(req, timeout=5) as r:
            return r.status, r.read().decode()
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode()


def test_page_and_networks_on_the_setup_network(setup_sim):
    lan, setup = setup_sim
    st, html = call(setup + "/")
    assert st == 200 and "Claude Tidbyt" in html and "/api/v1/wifi" in html
    st, body = call(setup + "/api/v1/wifi")
    d = json.loads(body)
    assert st == 200 and d["state"] == "setup" and "HomeNet" in [n["ssid"] for n in d["networks"]]
    assert "48271936" not in body  # the setup password is on the screen, not in the API
    st, scr = call(lan + "/api/v1/state", token=TOKEN)
    assert json.loads(scr)["view"] == "setup"  # the Tidbyt shows the setup screen by itself


def test_setup_network_reaches_nothing_else(setup_sim):
    _, setup = setup_sim
    assert call(setup + "/api/v1/state")[0] == 403
    assert call(setup + "/hooks", "POST", {"hook_event_name": "Stop"})[0] == 403
    assert call(setup + "/api/v1/input", "POST", {"button": "cross"})[0] == 403
    assert call(setup + "/status")[0] == 403  # the LAN status page (sessions, hosts) isn't on the setup network


def test_lan_cannot_change_wifi_even_with_token(setup_sim):
    lan, _ = setup_sim
    assert call(lan + "/setup", token=TOKEN)[0] == 403
    assert call(lan + "/api/v1/wifi", "POST", {"ssid": "Evil", "password": "12345678"}, token=TOKEN)[0] == 403
    assert call(lan + "/api/v1/wifi")[0] == 401  # status needs the token on the LAN


def test_wrong_password_then_join(setup_sim):
    lan, setup = setup_sim
    assert call(setup + "/api/v1/wifi", "POST", {"ssid": "HomeNet", "password": "short"})[0] == 400
    assert call(setup + "/api/v1/wifi", "POST", {"ssid": "HomeNet", "password": "wrongpassword"})[0] == 200
    end = time.time() + 5
    while json.loads(call(setup + "/api/v1/wifi")[1])["join"] != "failed":
        assert time.time() < end, "never reported failure"
        time.sleep(0.1)
    assert call(setup + "/api/v1/wifi", "POST", {"ssid": "HomeNet", "password": "correct horse"})[0] == 200
    end = time.time() + 5
    while (d := json.loads(call(setup + "/api/v1/wifi")[1]))["join"] != "ok":
        assert time.time() < end, d
        time.sleep(0.1)
    assert d["saved"] == "HomeNet"
    end = time.time() + 6  # then the setup network closes and the Tidbyt is on the LAN
    while (s := json.loads(call(lan + "/api/v1/state", token=TOKEN)[1]))["view"] == "setup":
        assert time.time() < end, "setup screen never closed"
        time.sleep(0.2)
    h = json.loads(call(lan + "/api/v1/wifi", token=TOKEN)[1])
    assert h["state"] == "up" and h["saved"] == "HomeNet"
    log = (ROOT / "logs" / "sim-test-wifi-setup.log").read_text()
    assert "correct horse" not in log and "wrongpassword" not in log  # passwords never logged


def test_menu_network_opens_its_level_and_never_touches_the_radio(setup_sim):
    """NETWORK in the menu opens its own level (status · WIFI ON/OFF · CHANGE WIFI · FORGET); just looking at it
    never touches the radio. ✕ on the status row shows the details screen."""
    lan, setup = setup_sim
    call(setup + "/api/v1/wifi", "POST", {"ssid": "HomeNet", "password": "correct horse"})
    end = time.time() + 8
    while json.loads(call(lan + "/api/v1/wifi", token=TOKEN)[1])["state"] != "up":
        assert time.time() < end
        time.sleep(0.2)
    call(lan + "/api/v1/input", "POST", {"button": "ps"}, token=TOKEN)
    call(lan + "/api/v1/input", "POST", {"button": "up"}, token=TOKEN)  # wraps to the last row: ABOUT
    call(lan + "/api/v1/input", "POST", {"button": "up"}, token=TOKEN)  # SETTINGS
    call(lan + "/api/v1/input", "POST", {"button": "up"}, token=TOKEN)  # CONTROLLER SETTINGS
    call(lan + "/api/v1/input", "POST", {"button": "up"}, token=TOKEN)  # NETWORK
    call(lan + "/api/v1/input", "POST", {"button": "cross"}, token=TOKEN)
    s = json.loads(call(lan + "/api/v1/state", token=TOKEN)[1])
    assert s["view"] == "menu" and s["menu_path"] == ["home", "network"] and s["menu_row"] == "net:status"
    call(lan + "/api/v1/input", "POST", {"button": "cross"}, token=TOKEN)  # details
    assert json.loads(call(lan + "/api/v1/state", token=TOKEN)[1])["view"] == "network"
    assert json.loads(call(lan + "/api/v1/wifi", token=TOKEN)[1])["state"] == "up"  # radio untouched
    call(lan + "/api/v1/input", "POST", {"button": "circle"}, token=TOKEN)
    assert json.loads(call(lan + "/api/v1/state", token=TOKEN)[1])["menu_path"] == ["home", "network"]


def test_status_page_without_token(setup_sim):
    lan, _ = setup_sim
    st, html = call(lan + "/status")
    assert st == 200 and "Claude Tidbyt" in html and "Claude sessions" in html
    for ep in ("/hooks/decide", "/api/v1/state", "/api/v1/pair"):  # endpoints advertised…
        assert ep in html, ep
    assert TOKEN not in html  # …but never the token
