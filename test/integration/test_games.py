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
    assert rows[-3:] == ["controller_settings", "settings", "about"]  # ABOUT last


def test_prism_opens_from_the_menu_plays_and_comes_back(sim):
    """PRISM sits right under DUSTRUN; ✕ starts, d-pad presses move (short pulses), ✕ fires, OPTIONS pauses in-game,
    ○ goes back to the menu (the run pauses), OPTIONS from the game resumes it."""
    sim.press("ps")
    rows = []
    for _ in range(30):
        rows.append(sim.state().get("menu_row"))
        sim.press("down")
        if sim.state().get("menu_row") == rows[0]:
            break
    assert "wisp" not in rows  # removed at the user's request
    assert rows.index("prism") == rows.index("dustrun") + 1
    assert rows[-1] == "about"
    open_row(sim, "prism")
    assert sim.state()["view"] == "prism"
    sim.press("cross")    # start
    sim.press("up")       # move
    sim.press("cross")    # fire
    sim.press("options")  # pause in-game: stays on the game
    assert sim.state()["view"] == "prism"
    sim.press("options")  # resume
    sim.press("circle")   # ○ = back to the menu
    assert sim.state()["view"] == "menu"
    open_row(sim, "prism")
    assert sim.state()["view"] == "prism"
    sim.press("ps")
    assert sim.state()["view"] == "menu"


def test_digdash_opens_from_the_menu_plays_and_comes_back(sim):
    """DIGDASH sits right under PRISM; ✕ starts and jumps, ↓ puts the shovel down in the air, ○ swipes the shovel
    (it never leaves the game), OPTIONS pauses in-game, only PS leaves (the run pauses), and the run is still there."""
    sim.press("ps")
    rows = []
    for _ in range(30):
        rows.append(sim.state().get("menu_row"))
        sim.press("down")
        if sim.state().get("menu_row") == rows[0]:
            break
    assert rows.index("digdash") == rows.index("prism") + 1
    assert rows[-1] == "about"
    open_row(sim, "digdash")
    assert sim.state()["view"] == "digdash"
    sim.press("cross")    # start
    sim.press("cross")    # jump
    sim.press("down")     # shovel down
    sim.press("circle")   # the shovel swipe: ○ / B never leaves the game
    assert sim.state()["view"] == "digdash"
    sim.press("options")  # pause in-game: stays on the game
    assert sim.state()["view"] == "digdash"
    sim.press("options")  # resume
    sim.press("ps")       # only PS / Home leaves
    assert sim.state()["view"] == "menu"
    open_row(sim, "digdash")
    assert sim.state()["view"] == "digdash"
    sim.press("ps")
    assert sim.state()["view"] == "menu"
