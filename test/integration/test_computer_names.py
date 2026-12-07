"""Renaming computers ("they all say Browser MacIntel"): from the web page (POST /api/v1/computers/name), on the
Tidbyt (PS → COMPUTERS → □ RENAME, the letter keyboard), and the name surviving a restart like the device's NVS."""
import json, subprocess

from simfixtures import SIM, ROOT, Sim, _wait_line, free_port, sim  # noqa: F401


def pair(s, name):
    st, b = s.request("POST", "/api/v1/pair", json.dumps({"name": name}).encode(), token=None)
    assert st == 202, b
    pid = json.loads(b)["pair_id"]
    s.request("POST", "/api/v1/input", json.dumps({"button": "cross"}).encode())  # ✕ on the controller
    return json.loads(s.request("GET", f"/api/v1/pair/{pid}", token=None)[1])["token"]


def home(s, token="default"):
    return json.loads(s.request("GET", "/api/v1/home", token=token)[1])


def rename(s, body, token):
    st, b = s.request("POST", "/api/v1/computers/name", json.dumps(body).encode(), token=token)
    return st, json.loads(b) if b else {}


def test_page_renames_computers(sim):  # noqa: F811
    a = pair(sim, "Browser MacIntel")
    b = pair(sim, "Browser MacIntel")
    assert home(sim)["computers"] == ["Browser MacIntel", "Browser MacIntel"]
    st, r = rename(sim, {"index": 0, "name": "  Safari on Mac "}, a)
    assert st == 200 and r["name"] == "Safari on Mac"
    st, r = rename(sim, {"self": True, "name": "Kitchen iPad"}, b)
    assert st == 200 and r["name"] == "Kitchen iPad"
    h = home(sim, token=b)
    assert h["computers"] == ["Safari on Mac", "Kitchen iPad"]
    info = h["computers_info"]
    assert [c["self"] for c in info] == [False, True]  # which one is this browser
    assert "page" in info[1]["uses"]
    assert a not in json.dumps(h) and b not in json.dumps(h)  # keys are never on the page
    # bad names are refused, nothing changes
    for bad in ({"index": 0, "name": ""}, {"index": 0, "name": "x" * 24}, {"index": 0, "name": "tab\there"},
                {"index": 0}):
        assert rename(sim, bad, a)[0] == 400, bad
    assert rename(sim, {"index": 9, "name": "Nope"}, a)[0] == 404
    assert home(sim)["computers"] == ["Safari on Mac", "Kitchen iPad"]
    # keys still work after renaming
    assert sim.request("GET", "/api/v1/state", token=a)[0] == 200
    if sim.token:  # the WiFi link: a stranger can't rename
        assert rename(sim, {"index": 0, "name": "Hacked"}, None)[0] == 401
        assert rename(sim, {"index": 0, "name": "Hacked"}, "0" * 32)[0] == 401


def test_rename_on_the_tidbyt_with_the_keyboard(sim):  # noqa: F811
    pair(sim, "Browser MacIntel")
    sim.press("ps")
    for _ in range(30):
        if sim.state().get("menu_row") == "computers":
            break
        sim.press("down")
    sim.press("cross")
    assert sim.state()["view"] == "computers"
    sim.press("square")  # □ RENAME
    assert sim.state()["view"] == "name_keys"
    for _ in range(16):  # delete the old name
        sim.press("square")
    for key in ["cross", "right", "right", "right", "cross"]:  # A, then D (keyboard row ABCDEFGHIJ)
        sim.press(key)
    sim.press("options")  # save
    assert sim.state()["view"] == "computers"
    assert home(sim)["computers"] == ["AD"]


def test_renamed_computer_survives_a_restart(tmp_path):
    clients = tmp_path / "clients.bin"

    def start():
        port = free_port()
        p = subprocess.Popen([str(SIM), "--port", str(port), "--clients", str(clients)], cwd=ROOT,
                             stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        _wait_line(p, "sim ready")
        return p, Sim(port, None, p)

    p, s = start()
    try:
        a = pair(s, "Browser MacIntel")
        assert rename(s, {"index": 0, "name": "Desk Mac"}, a)[0] == 200
    finally:
        p.terminate()
        p.wait(timeout=5)
    p, s = start()
    try:
        assert home(s)["computers"] == ["Desk Mac"]
        assert s.request("GET", "/api/v1/state", token=a)[0] == 200
    finally:
        p.terminate()
        p.wait(timeout=5)
