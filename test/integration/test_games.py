"""The games in the PS menu, driven through the HTTP API like a controller: LANDER sits right under SNAKE,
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
