"""The games in the PS menu, driven through the HTTP API like a controller: LANDER sits right under SNAKE, DUSTRUN under LANDER,
OPTIONS pauses in-game, ○ goes back to the menu (the game pauses), PS too."""


def open_row(sim, row: str):
    sim.press("ps")
    for _ in range(30):
        if sim.state().get("menu_row") == row:
            break
        sim.press("down")
    assert sim.state()["menu_row"] == row
    sim.press("cross")


def test_lander_opens_from_the_menu_and_comes_back(sim):
    open_row(sim, "snake")
    assert sim.state()["view"] == "snake"
    open_row(sim, "lander")
    assert sim.state()["view"] == "lander"
    sim.press("cross")    # launch
    sim.press("options")  # pause in-game: stays on the game
    assert sim.state()["view"] == "lander"
    sim.press("options")  # resume
    sim.press("circle")   # ○ = back to the menu
    assert sim.state()["view"] == "menu"
    open_row(sim, "lander")
    assert sim.state()["view"] == "lander"
    sim.press("ps")
    assert sim.state()["view"] == "menu"


def test_options_on_snake_stays_on_the_game(sim):
    open_row(sim, "snake")
    sim.press("right")
    sim.press("options")
    assert sim.state()["view"] == "snake"
    sim.press("circle")
    assert sim.state()["view"] == "menu"


def test_dustrun_opens_from_the_menu_and_comes_back(sim):
    """DUSTRUN sits right under LANDER (the settings and ABOUT stay last); ✕ starts the lights, OPTIONS pauses
    in-game, ○ goes back to the menu (the race pauses), ✕ from the menu row resumes it."""
    open_row(sim, "dustrun")
    assert sim.state()["view"] == "dustrun"
    sim.press("cross")    # the lights
    sim.press("up")       # a throttle pulse (keyboard / API presses pulse)
    sim.press("options")  # pause in-game: stays on the game
    assert sim.state()["view"] == "dustrun"
    sim.press("options")  # resume
    sim.press("circle")   # ○ = back to the menu
    assert sim.state()["view"] == "menu"
    open_row(sim, "dustrun")
    assert sim.state()["view"] == "dustrun"
    sim.press("cross")    # ✕ resumes the paused race
    sim.press("ps")
    assert sim.state()["view"] == "menu"


def test_dustrun_row_sits_between_the_games_and_the_settings(sim):
    sim.press("ps")
    rows = []
    for _ in range(30):
        rows.append(sim.state().get("menu_row"))
        sim.press("down")
        if sim.state().get("menu_row") == rows[0]:
            break
    assert rows.index("dustrun") == rows.index("lander") + 1
    assert rows[-2:] == ["controller_settings", "about"]  # ABOUT last


def test_wisp_opens_from_the_menu_flies_and_comes_back(sim):
    """WISP sits right under DUSTRUN; ✕ flies (each API press is a short burst), OPTIONS pauses in-game,
    ○ goes back to the menu (the run pauses), OPTIONS from the game resumes it."""
    sim.press("ps")
    rows = []
    for _ in range(30):
        rows.append(sim.state().get("menu_row"))
        sim.press("down")
        if sim.state().get("menu_row") == rows[0]:
            break
    assert rows.index("wisp") == rows.index("dustrun") + 1
    assert rows[-1] == "about"
    open_row(sim, "wisp")
    assert sim.state()["view"] == "wisp"
    sim.press("cross")    # fly
    sim.press("cross")    # another burst
    sim.press("options")  # pause in-game: stays on the game
    assert sim.state()["view"] == "wisp"
    sim.press("options")  # resume
    sim.press("circle")   # ○ = back to the menu
    assert sim.state()["view"] == "menu"
    open_row(sim, "wisp")
    assert sim.state()["view"] == "wisp"
    sim.press("ps")
    assert sim.state()["view"] == "menu"
