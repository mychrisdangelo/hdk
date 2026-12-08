"""ABOUT (PS menu) and the unit Tidbyt name, through the sim's HTTP API: the page sets the Tidbyt name (token), health /
home show it with the build, ABOUT pages through with the controller and comes back to the menu."""
import json

from test_games import open_row


def test_about_opens_pages_and_comes_back(sim):
    open_row(sim, "about")
    st = sim.state()
    assert st["view"] == "about" and st["about_page"] == 0
    sim.press("down")
    assert sim.state()["about_page"] == 1
    sim.press("up")
    sim.press("up")  # the first page stays
    assert sim.state()["about_page"] == 0
    sim.press("circle")
    assert sim.state()["view"] == "menu"


def test_tidbyt_name_from_the_page_shows_in_health_and_home(sim):
    st, body = sim.request("POST", "/api/v1/tidbyt_name", b'{"tidbyt_name":"desk"}', token=None)
    if sim.token:  # a sim with a token: the Tidbyt name needs it (anyone else gets 401)
        assert st == 401
        st, body = sim.request("POST", "/api/v1/tidbyt_name", b'{"tidbyt_name":"desk"}')
    assert st == 200, body
    assert json.loads(body)["tidbyt_name"] == "DESK"
    st, body = sim.request("POST", "/api/v1/tidbyt_name", b'{"tidbyt_name":"<script>"}')
    assert st == 400
    h = json.loads(sim.request("GET", "/api/v1/health")[1])
    assert h["tidbyt_name"] == "DESK"
    assert h["commit"] and h["commit"] != "-"  # extra_scripts/version.py stamped the sim
    assert h["built"] and h["built"] != "-"
    home = json.loads(sim.request("GET", "/api/v1/home", token=None)[1])
    assert home["unit"]["tidbyt_name"] == "DESK" and home["commit"] == h["commit"]
    assert sim.request("POST", "/api/v1/tidbyt_name", b'{"tidbyt_name":""}')[0] == 200  # "" removes it
    assert json.loads(sim.request("GET", "/api/v1/health")[1])["tidbyt_name"] == ""
