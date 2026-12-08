"""Session NAMES over every link: /api/v1/name (the user's word; /api/v1/nickname and /api/v1/focus still work),
the suggested names (GET /api/v1/names, the same list as the Tidbyt's PICK A NAME), and naming a session on the
Tidbyt with controller presses: PS → the session → NAME → PICK A NAME / TYPE A NAME."""
import json


def name_session(sim, sid="s-name"):
    body = {"session_id": sid, "hook_event_name": "UserPromptSubmit", "cwd": "/Users/me/Developer/hdk", "prompt": "go"}
    assert sim.request("POST", "/hooks", json.dumps(body).encode())[0] == 200


def walk_to(sim, row):
    for _ in range(40):
        if sim.state().get("menu_row") == row:
            return
        sim.press("down")
    assert sim.state().get("menu_row") == row, sim.state().get("menu_row")


def open_name_level(sim):
    sim.press("ps")
    walk_to(sim, "session")
    sim.press("cross")
    walk_to(sim, "name")
    sim.press("cross")
    assert sim.state()["menu_path"][-1] == "name"


def test_name_endpoint_and_the_older_spellings(sim):
    name_session(sim)
    st, data = sim.request("POST", "/api/v1/name", json.dumps({"session_id": "s-name", "name": "harbor"}).encode())
    r = json.loads(data)
    assert st == 200 and r["name"] == "HARBOR" and r["nickname"] == "HARBOR"
    s = sim.state()["sessions"][0]
    assert s["name"] == s["nickname"] == s["focus"] == "HARBOR"
    assert json.loads(sim.request("GET", "/api/v1/home", token=None)[1])["sessions"][0]["name"] == "HARBOR"
    assert sim.request("POST", "/api/v1/nickname", json.dumps({"session_id": "s-name", "nickname": "x"}).encode())[0] == 200
    assert sim.state()["sessions"][0]["name"] == "X"
    assert sim.request("POST", "/api/v1/name", b'{"session_id":"s-name"}')[0] == 400


def test_suggested_names_are_served_open(sim):
    st, data = sim.request("GET", "/api/v1/names", token=None)
    names = json.loads(data)["names"]
    assert st == 200 and 280 <= len(names) <= 340
    assert names == sorted(set(names)) and all(n.isalpha() and n.isupper() and len(n) <= 8 for n in names)
    assert {"TESTS", "DOCS", "BUILD", "REVIEW", "FIX", "DEPLOY"} <= set(names)  # the old fixed words


def test_pick_a_name_on_the_tidbyt(sim):
    name_session(sim)
    open_name_level(sim)
    assert sim.state()["menu_row"] == "name:pick"  # no name yet: the cursor starts on PICK A NAME
    sim.press("cross")
    assert sim.state()["view"] == "name_list"
    names = json.loads(sim.request("GET", "/api/v1/names", token=None)[1])["names"]
    want = next(i for i, n in enumerate(names) if n[0] == "I")  # the list starts at the repo's letter (HDK → H)
    sim.press("r1")  # next letter: the first I name
    sim.press("cross")
    s = sim.state()
    assert s["view"] == "menu" and s["menu_path"][-1].startswith("session")
    assert s["sessions"][0]["name"] == names[want]


def test_type_a_name_on_the_tidbyt_and_cancel(sim):
    name_session(sim)
    open_name_level(sim)
    sim.press("down")
    assert sim.state()["menu_row"] == "name:type"
    sim.press("cross")
    assert sim.state()["view"] == "name_keys"
    for b in ("cross", "right", "cross", "right", "cross"):  # A B C
        sim.press(b)
    sim.press("options")  # save
    assert sim.state()["sessions"][0]["name"] == "ABC"
    sim.press("cross")  # NAME again (the cursor stayed on it)
    walk_to(sim, "name:type")
    sim.press("cross")
    sim.press("square")
    sim.press("circle")  # cancel: unchanged
    s = sim.state()
    assert s["view"] == "menu" and s["menu_path"][-1] == "name" and s["sessions"][0]["name"] == "ABC"
