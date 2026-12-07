"""tb.py connect over WiFi: discover the device, check the token, write hooks (diff shown with the token redacted)."""
import json
import os
import subprocess
import sys

from simfixtures import ROOT, SIM, _wait_line, free_port

sys.path.insert(0, str(ROOT / "tools"))
from tb import hook_target  # noqa: E402

TOKEN = "connect-test-token-0123456789"


def run_tb(*args, env_extra=None):
    env = {**os.environ, "TIDBYT_TOKEN": TOKEN, **(env_extra or {})}
    return subprocess.run([sys.executable, str(ROOT / "tools" / "tb.py"), *args], cwd=ROOT, env=env,
                          capture_output=True, text=True, timeout=60)


def test_connect_over_wifi_writes_token_hooks(tmp_path):
    port = free_port()
    sim = subprocess.Popen([str(SIM), "--port", str(port), "--wifi", "--token", TOKEN], cwd=ROOT,
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    try:
        _wait_line(sim, "sim ready")
        url = f"http://localhost.:{port}"  # "localhost." is not treated as local → the WiFi discovery path
        dry = run_tb("connect", "--url", url, "--dir", str(tmp_path), "--host", "mac-test")
        assert dry.returncode == 0, dry.stderr
        assert TOKEN not in dry.stdout and "<device token>" in dry.stdout  # never show the secret
        assert "token accepted" in dry.stderr
        assert not (tmp_path / ".claude" / "settings.local.json").exists()
        done = run_tb("connect", "--url", url, "--dir", str(tmp_path), "--host", "mac-test", "--yes")
        assert done.returncode == 0, done.stderr
        cfg = json.loads((tmp_path / ".claude" / "settings.local.json").read_text())
        h = cfg["hooks"]["PermissionRequest"][0]["hooks"][0]
        assert h["type"] == "command" and h["command"].startswith("curl -sf ") and h["command"].endswith("|| true")
        assert hook_target(h) == (url, TOKEN)
        # no token the Tidbyt accepts → offers controller-approved pairing instead, writes nothing
        bad = run_tb("connect", "--url", url, "--dir", str(tmp_path / "other"), env_extra={"TIDBYT_TOKEN": "nope"})
        assert bad.returncode == 0 and "ask the Tidbyt to pair" in bad.stdout
        assert not (tmp_path / "other" / ".claude" / "settings.local.json").exists()
        # disconnect removes them again
        assert run_tb("disconnect", "--dir", str(tmp_path), "--yes").returncode == 0
        assert not (tmp_path / ".claude" / "settings.local.json").exists()
    finally:
        sim.terminate()
        sim.wait(timeout=5)


def test_connect_to_nothing_fails_with_advice(tmp_path):
    r = run_tb("connect", "--url", "http://no-such-tidbyt-xyz.invalid", "--dir", str(tmp_path))
    assert r.returncode != 0 and "cannot resolve" in r.stderr
