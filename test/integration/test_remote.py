"""The web page's Remote: drive the Tidbyt with no controller (POST /api/v1/input {button, action}). Over every link
the page uses (direct, the USB bridge, WiFi with a token): presses move the screen, down/hold/up hold a button, the
page carries the controller's names and face positions, and nobody without the token can drive it (nor anyone on the
WiFi setup network)."""
import json
import subprocess

import pytest

from simfixtures import ROOT, SIM, free_port  # noqa: F401  (free_port/SIM used by the setup-network test)
from test_wifi_setup import TOKEN as SETUP_TOKEN, call


def press(sim, button, action=None, token="default"):
    body = {"button": button}
    if action:
        body["action"] = action
    return sim.request("POST", "/api/v1/input", json.dumps(body).encode(), token=token)


def test_remote_drives_the_menu(sim):
    assert sim.state()["view"] == "home"
    st, _ = press(sim, "ps")
    assert st == 200 and sim.state()["view"] == "menu"
    press(sim, "down")
    press(sim, "circle")
    assert sim.state()["view"] == "home"  # ○ from the menu's top: back where it came from


def test_remote_holds_a_button_and_lets_go(sim):
    st, _ = press(sim, "ps", "down")  # down = a press: the menu opens
    assert st == 200 and sim.state()["view"] == "menu"
    assert press(sim, "ps", "hold")[0] == 200  # keeps it held, no second press
    assert sim.state()["view"] == "menu"
    assert press(sim, "ps", "up")[0] == 200
    press(sim, "circle")
    assert sim.state()["view"] == "home"
    st, body = press(sim, "cross", "wiggle")
    assert st == 400 and b"action" in body


def test_home_tells_the_page_the_controllers_names_and_face(sim):
    st, body = sim.request("GET", "/api/v1/home")
    assert st == 200
    rm = json.loads(body)["controller"]["remote"]
    assert rm["names"]["cross"] == "✕" and rm["names"]["ps"] == "PS"  # PlayStation names before any controller
    assert rm["face"] == {"bottom": "cross", "right": "circle", "left": "square", "top": "triangle"}


def test_page_has_the_remote(sim):
    st, html = sim.request("GET", "/")
    assert st == 200
    for s in (b"id=s-remote", b"id=rpad", b"/api/v1/input", b"action", b"data-pos=bottom", b"Enter"):
        assert s in html, s


def test_nobody_without_the_token_can_drive_it(sim):
    if not sim.token:
        pytest.skip("this link is trusted (direct / USB) or open: no token to withhold")
    view = sim.state()["view"]
    for tok in (None, "wrong-token"):
        st, _ = press(sim, "ps", token=tok)
        assert st == 401
        st, _ = press(sim, "ps", "down", token=tok)
        assert st == 401
    assert sim.state()["view"] == view  # nothing moved


def test_not_from_the_wifi_setup_network():
    port, sport = free_port(), free_port()
    log = open(ROOT / "logs" / "sim-test-remote-setup.log", "w")
    p = subprocess.Popen([str(SIM), "--port", str(port), "--setup", "--setup-port", str(sport), "--token", SETUP_TOKEN],
                         cwd=ROOT, stdout=subprocess.PIPE, stderr=log, text=True)
    try:
        assert p.stdout.readline().startswith("sim ready")
        setup = f"http://127.0.0.1:{sport}"
        for tok in (None, SETUP_TOKEN):  # not even with the token: only WiFi setup answers there
            st, _ = call(setup + "/api/v1/input", "POST", {"button": "ps"}, token=tok)
            assert st == 403
    finally:
        p.terminate()
        p.wait(timeout=5)
        log.close()
