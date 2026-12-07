"""SETTINGS through the sim's HTTP API: the PS menu row (between CONTROLLER SETTINGS and ABOUT), changing values on
the Tidbyt, the page's /api/v1/settings round trip (token on WiFi, refused bad values, never on the setup network),
READ's ↑/↓ being the saved TEXT SPEED, and the web page carrying the Settings section."""
import json

from test_games import open_row
from test_wifi_setup import call, setup_sim  # noqa: F401  (fixture)


def settings(sim):
    st, body = sim.request("GET", "/api/v1/settings")
    assert st == 200, body
    return json.loads(body)


def test_settings_row_sits_before_about(sim):
    sim.press("ps")
    rows = []
    for _ in range(30):
        rows.append(sim.state().get("menu_row"))
        sim.press("down")
        if sim.state().get("menu_row") == rows[0]:
            break
    assert rows[-3:] == ["controller_settings", "settings", "about"]


def test_brightness_and_rumble_change_on_the_tidbyt(sim):
    before = settings(sim)
    open_row(sim, "settings")
    st = sim.state()
    assert st["view"] == "settings" and st["settings_row"] == 0 and st["settings_page"] == "list"
    sim.press("right")
    assert settings(sim)["brightness"] == min(before["brightness"] + 1, 7)
    sim.press("left")
    for _ in range(6):
        sim.press("down")  # RUMBLE, the last row
    sim.press("cross")
    assert settings(sim)["rumble"] is (not before["rumble"])
    sim.press("cross")  # back as it was (a real device keeps it)
    assert settings(sim)["rumble"] is before["rumble"]
    sim.press("down")  # DEFAULTS (✕ there only arms "SURE?"; not pressed here)
    sim.press("down")  # wraps to BRIGHT
    sim.press("down")
    sim.press("cross")  # COLOURS → the balance page
    assert sim.state()["settings_page"] == "colours"
    sim.press("circle")
    assert sim.state()["settings_page"] == "list"
    sim.press("circle")
    assert sim.state()["view"] == "menu"


def test_page_round_trip_and_refusals(sim):
    before = settings(sim)
    if sim.token:  # WiFi-like link: the token is needed
        assert sim.request("POST", "/api/v1/settings", b'{"brightness":5}', token=None)[0] == 401
        assert sim.request("GET", "/api/v1/settings", token=None)[0] == 401
    st, body = sim.request("POST", "/api/v1/settings",
                           b'{"brightness":5,"green":85,"saver_after":15,"text_speed":"fast","preview":true}')
    assert st == 200, body
    d = json.loads(body)
    assert (d["brightness"], d["green"], d["saver_after"], d["text_speed"]) == (5, 85, 15, "fast")
    assert sim.state()["read_speed"] == 2  # READ's ↑/↓ speed is the same setting
    assert sim.request("POST", "/api/v1/settings", b'{"brightness":9}')[0] == 400
    assert sim.request("POST", "/api/v1/settings", b'{"off_after":45}')[0] == 400
    assert settings(sim)["brightness"] == 5  # unchanged by the refusals
    keys = ("brightness", "red", "green", "blue", "saver_after", "off_after", "text_speed", "rumble", "colour_order")
    restore = {k: before[k] for k in keys}
    assert sim.request("POST", "/api/v1/settings", json.dumps(restore).encode())[0] == 200


def test_page_has_the_settings_section(sim):
    st, html = sim.request("GET", "/")
    assert st == 200
    assert b"id=s-settings" in html and b"/api/v1/settings" in html


def test_setup_network_cannot_reach_settings(setup_sim):  # noqa: F811
    lan, setup = setup_sim
    assert call(setup + "/api/v1/settings")[0] == 403
    assert call(setup + "/api/v1/settings", "POST", {"brightness": 7})[0] == 403
    assert call(lan + "/api/v1/settings", "POST", {"brightness": 7})[0] == 401  # LAN without the token
    st, body = call(lan + "/api/v1/settings", "POST", {"brightness": 7}, token="lan-token")
    assert st == 200 and json.loads(body)["brightness"] == 7
