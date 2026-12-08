"""Controller kinds through the simulator: --pad pretends a Switch Pro Controller is connected. /api/v1/state
reports the controller + what its buttons do; CONTROLLER SETTINGS (above ABOUT, the last menu row) flips the face layout.
API presses are roles ("cross" = confirm) whatever controller is connected."""
import pytest


@pytest.mark.sim_args("--pad", "switch_pro")
def test_switch_pro_labels_and_settings_screen(sim):
    c = sim.state()["controller"]
    assert c["kind"] == "switch_pro" and c["connected"]
    assert (c["layout"], c["confirm"], c["back"], c["menu"]) == ("RIGHT = YES", "A", "B", "HOME")

    sim.press("ps")
    sim.press("up")  # wraps to the last row: ABOUT
    sim.press("up")  # SETTINGS
    sim.press("up")  # CONTROLLER SETTINGS
    sim.press("cross")
    assert sim.state()["view"] == "controller_settings"

    sim.press("right")  # flip: B (bottom) confirms, like a PlayStation pad
    c = sim.state()["controller"]
    assert (c["layout"], c["confirm"], c["back"]) == ("BOTTOM = YES", "B", "A")
    sim.press("cross")  # confirm never toggles on this screen (it would move under your thumb)
    assert sim.state()["controller"]["layout"] == "BOTTOM = YES"

    sim.press("triangle")  # △ flips back
    assert sim.state()["controller"]["layout"] == "RIGHT = YES"
    sim.press("circle")
    assert sim.state()["view"] == "menu"


@pytest.mark.sim_args("--pad", "switch_pro")
def test_api_cross_still_confirms_with_a_switch_pad(sim):
    sim.hook("session_start")
    import threading
    out = {}
    t = threading.Thread(target=lambda: out.update(r=sim.hook("permission_request_bash", decide=True)))
    t.start()
    sim.wait_pending(1)
    sim.press("cross")
    t.join(10)
    status, body = out["r"]
    assert status == 200
    assert body["hookSpecificOutput"]["decision"]["behavior"] == "allow"


def test_default_controller_is_dualsense(sim):
    c = sim.state()["controller"]
    assert c["kind"] in ("dualsense", "dualshock4", "switch_pro", "joycon", "other")
    if sim.kind.startswith("device"):
        return  # a real Tidbyt reports whatever is (or was last) connected
    assert c["kind"] == "dualsense"
    assert (c["confirm"], c["back"], c["menu"], c["connected"]) == ("CROSS", "CIRCLE", "PS", False)
