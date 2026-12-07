"""Pairing a controller from the web page (POST /api/v1/controller/pair | stop) through every link the page uses:
direct, the USB bridge (tether) and WiFi (token). --pair-finds plays a Joy-Con turning up during the search: seen
after 1 s, connected at 2.5 s; a page-started search then closes itself ~4 s later. All marked with sim flags, so
the real-device variant is skipped (these change the controller pairing of whatever they run against)."""
import json
import time

import pytest

FINDS = pytest.mark.sim_args("--pair-finds", "joycon")


def home_pairing(sim) -> tuple[dict, dict]:
    status, body = sim.request("GET", "/api/v1/home")
    assert status == 200
    c = json.loads(body)["controller"]
    return c, c["pairing"]


def wait_for(sim, pred, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        c, pr = home_pairing(sim)
        if pred(c, pr):
            return c, pr
        time.sleep(0.2)
    raise AssertionError(f"timed out; last: {home_pairing(sim)}")


@FINDS
def test_page_pairs_a_controller_end_to_end(sim):
    c, pr = home_pairing(sim)
    assert pr["state"] == "idle"
    assert [h["kind"] for h in pr["how_to"]][0] == "dualsense"  # no controller yet: PS first
    assert any("SYNC" in h["text"] for h in pr["how_to"])
    status, body = sim.request("POST", "/api/v1/controller/pair", b"{}")
    assert status == 200 and json.loads(body)["state"] == "searching"
    assert sim.state()["view"] == "pair"  # the Tidbyt shows the pairing screen too
    _, pr = wait_for(sim, lambda c, pr: pr.get("found"))
    assert pr["state"] == "searching" and pr["from_page"] and 170 <= pr["left_s"] <= 180
    assert pr["found"] == "SIM JOY-CON"
    c, pr = wait_for(sim, lambda c, pr: pr["state"] == "connected")
    assert c["connected"] and c["kind"] == "joycon"
    c, pr = wait_for(sim, lambda c, pr: sim.state()["view"] == "home")  # closed by itself: the radio is free
    assert pr["state"] == "connected" and pr["connected_name"] == "SIM JOY-CON"
    assert pr["how_to"][0]["kind"] == "joycon"  # the Joy-Con's steps first now


@FINDS
def test_page_stops_and_forget_is_guarded(sim):
    assert sim.request("POST", "/api/v1/controller/stop", b"{}")[0] == 409  # not searching
    status, _ = sim.request("POST", "/api/v1/controller/pair", b'{"forget":true}')
    assert status == 200
    status, body = sim.request("POST", "/api/v1/controller/pair", b'{"forget":true}')  # a double click
    assert status == 429 and b"just forgotten" in body
    assert sim.request("POST", "/api/v1/controller/stop", b"{}")[0] == 200
    assert sim.state()["view"] == "home"
    assert home_pairing(sim)[1]["state"] == "stopped"


@FINDS
def test_page_pairing_needs_the_token_on_wifi(sim):
    if sim.kind != "wifi":
        pytest.skip("the token rule is for the network link (direct sim and the USB cable are trusted / open)")
    assert sim.request("POST", "/api/v1/controller/pair", b"{}", token=None)[0] == 401
    assert sim.request("POST", "/api/v1/controller/stop", b"{}", token="wrong")[0] == 401
    assert home_pairing(sim)[1]["state"] == "idle"


@FINDS
def test_page_has_the_controller_section(sim):
    status, body = sim.request("GET", "/")
    assert status == 200
    for s in (b"id=s-controller", b"Pair a controller", b"Forget controllers and pair", b"Stop searching",
              b"/api/v1/controller/pair", b"/api/v1/controller/stop"):
        assert s in body, s
