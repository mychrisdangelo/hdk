"""tidbyt-repoint: moves every Tidbyt hook + MCP entry to the new address, leaves everything else alone."""
import json, subprocess, sys
from pathlib import Path

from simfixtures import ROOT, sim  # noqa: F401

SCRIPT = ROOT / ".claude/skills/tidbyt-repoint/repoint.py"
sys.path.insert(0, str(ROOT / "tools"))
from tb import hooks_config  # noqa: E402


def test_repoint_moves_hooks_and_mcp(sim, tmp_path):  # noqa: F811
    home, proj = tmp_path / "home", tmp_path / "proj"
    (home / ".claude").mkdir(parents=True)
    (proj / ".claude").mkdir(parents=True)
    old = "http://10.255.255.1"
    cfg = hooks_config(old, "mac-a", sim.token or "")
    cfg["hooks"]["Stop"].append({"hooks": [{"type": "command", "command": "echo mine"}]})  # not ours: untouched
    cfg["permissions"] = {"allow": ["Bash(ls)"]}
    (proj / ".claude/settings.local.json").write_text(json.dumps(cfg))
    bridge = hooks_config("http://127.0.0.1:8064", "mac-a", False)  # USB bridge: follows the cable, untouched
    (home / ".claude/settings.json").write_text(json.dumps(bridge))
    hdr = {"X-Tidbyt-Token": sim.token} if sim.token else {}
    (home / ".claude.json").write_text(json.dumps({
        "mcpServers": {"tidbyt": {"type": "http", "url": old + "/mcp", "headers": hdr},
                       "other": {"type": "http", "url": "https://example.com/mcp"}},
        "projects": {str(proj): {"mcpServers": {}}}, "numStartups": 7}))

    r = subprocess.run([sys.executable, str(SCRIPT), "--to", sim.base, "--home", str(home)], cwd=proj,
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert "Not written" in r.stdout and old in (proj / ".claude/settings.local.json").read_text()  # dry run
    if sim.token:
        assert sim.token not in r.stdout + r.stderr

    r = subprocess.run([sys.executable, str(SCRIPT), "--to", sim.base, "--home", str(home), "--yes"], cwd=proj,
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    local = (proj / ".claude/settings.local.json").read_text()
    assert old not in local and local.count(sim.base + "/hooks") == sum(len(g["hooks"]) for gs in hooks_config(old, "m", "")["hooks"].values() for g in gs)
    assert "echo mine" in local and "Bash(ls)" in local
    assert json.loads((home / ".claude/settings.json").read_text()) == bridge
    cj = json.loads((home / ".claude.json").read_text())
    assert cj["mcpServers"]["tidbyt"]["url"] == sim.base + "/mcp"
    assert cj["mcpServers"]["other"]["url"] == "https://example.com/mcp" and cj["numStartups"] == 7
    assert (proj / ".claude/settings.local.json.bak-tidbyt").exists()

    r = subprocess.run([sys.executable, str(SCRIPT), "--to", sim.base, "--home", str(home)], cwd=proj,
                       capture_output=True, text=True)
    assert "Nothing to change" in r.stdout  # idempotent


def test_repoint_refuses_a_non_tidbyt(tmp_path):
    home = tmp_path / "home"
    (home / ".claude").mkdir(parents=True)
    (home / ".claude/settings.json").write_text(json.dumps(hooks_config("http://10.255.255.1", "mac-a", "t")))
    r = subprocess.run([sys.executable, str(SCRIPT), "--to", "http://127.0.0.1:9", "--home", str(home), "--yes"],
                       cwd=tmp_path, capture_output=True, text=True)
    assert r.returncode != 0 and "no Tidbyt answering" in r.stderr
    assert "10.255.255.1" in (home / ".claude/settings.json").read_text()


def test_repoint_fixes_mcp_json_skips_broken_files_and_takes_a_bare_address(sim, tmp_path):  # noqa: F811
    home, proj = tmp_path / "home", tmp_path / "proj"
    (home / ".claude").mkdir(parents=True)
    (proj / ".claude").mkdir(parents=True)
    old = "http://10.255.255.1"
    hdr = {"X-Tidbyt-Token": sim.token} if sim.token else {}
    (proj / ".mcp.json").write_text(json.dumps({"mcpServers": {
        "my-tidbyt": {"type": "http", "url": old + "/mcp", "headers": {"X-Tidbyt-Token": sim.token or "t"}},
        "tidbyt": {"type": "http", "url": old + "/mcp", "headers": hdr},
        "other": {"type": "http", "url": "https://example.com/mcp"}}}))
    (proj / ".claude/settings.local.json").write_text("{ broken")  # skipped with a warning, never rewritten
    (home / ".claude.json").write_text(json.dumps({"projects": {str(proj): {}}}))
    bare = sim.base.replace("http://", "")  # "127.0.0.1:port", as read off the screen
    r = subprocess.run([sys.executable, str(SCRIPT), "--to", bare, "--home", str(home), "--yes"], cwd=proj,
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert "skip" in r.stderr and (proj / ".claude/settings.local.json").read_text() == "{ broken"
    servers = json.loads((proj / ".mcp.json").read_text())["mcpServers"]
    assert servers["tidbyt"]["url"] == sim.base + "/mcp" and servers["my-tidbyt"]["url"] == sim.base + "/mcp"
    assert servers["other"]["url"] == "https://example.com/mcp"
    if sim.token:
        assert sim.token not in r.stdout + r.stderr
