"""tools/smoke.py (`tb.py smoke`), the post-flash soak. It passes against the simulator over every link, and its
checks fire on a fake device whose /api/v1/health tells a scripted story (reboot, stalled frames, low stack/heap,
gone). Never pointed at real hardware here."""
import argparse
import json
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import smoke  # noqa: E402


def args(url: str, tmp_path, **kw) -> argparse.Namespace:
    p = argparse.ArgumentParser()
    smoke.add_args(p)
    a = p.parse_args(["--url", url, "--out", str(tmp_path / "smoke.json")])
    for k, v in kw.items():
        setattr(a, k, v)
    return a


def test_smoke_passes_against_the_sim(sim, tmp_path):
    if sim.kind.startswith("device"):
        pytest.skip("not against hardware from the test suite")
    r = smoke.run(args(sim.base, tmp_path, seconds=3, poll=1.0, body_kb=4), sim.token)
    print(f"\n[{sim.kind}] {r.requests} requests, statuses {r.by_status}, health {r.health[-1]}")
    assert r.ok, r.reasons
    assert r.requests > 50 and r.failures == 0
    assert len(r.health) >= 3 and r.health[-1][2] > r.health[0][2]  # frames went up
    assert r.health[-1][3] is not None  # the sim reports stack_free_shell
    assert "heap_internal" in r.not_reported  # the sim has no heap figures: skipped, not failed
    rep = json.loads((tmp_path / "smoke.json").read_text())
    assert rep["ok"] and rep["latency_ms"]["hooks"]["n"] > 0
    assert sim.state()["sessions"] == []  # cleaned up with /api/v1/reset


class Fake:
    """A pretend Tidbyt: every endpoint says 200 {}, /api/v1/health follows `script` (one dict per poll, last repeats)."""

    def __init__(self, script):
        self.script, self.n = script, 0
        fake = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def reply(self):
                n = int(self.headers.get("Content-Length") or 0)
                self.rfile.read(n)
                if self.path == "/api/v1/health":
                    h = fake.script[min(fake.n, len(fake.script) - 1)]
                    fake.n += 1
                    body = json.dumps(h).encode()
                else:
                    body = b"{}"
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            do_GET = do_POST = reply

        self.srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.url = f"http://127.0.0.1:{self.srv.server_address[1]}"
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def close(self):
        self.srv.shutdown()
        self.srv.server_close()


def health(up, frames, stack=5000, heap=40000, heap_min=30000):
    return {"ok": True, "uptime_ms": up, "sessions": 0, "pending": 0,
            "device": {"frames": frames, "stack_free_shell": stack, "heap_internal": heap, "heap_min_internal": heap_min}}


@pytest.mark.parametrize("script,reason", [
    ([health(1000, 10), health(3000, 50), health(500, 60)], "REBOOTED"),
    ([health(1000, 10), health(3000, 10)], "frames stalled"),
    ([health(1000, 10), health(3000, 50, stack=600)], "stack_free_shell 600 < floor 1024"),
    ([health(1000, 10), health(3000, 50, heap_min=9000)], "heap_min_internal 9000 < floor 12000"),
    ([{"ok": True, "authed": False}], "not authorized"),
])
def test_smoke_catches_what_a_bad_flash_looks_like(tmp_path, script, reason):
    f = Fake(script)
    try:
        r = smoke.run(args(f.url, tmp_path, seconds=4, poll=0.01, body_kb=1), None)
    finally:
        f.close()
    assert not r.ok
    assert any(reason in x for x in r.reasons), r.reasons


def test_smoke_notices_a_device_that_goes_away(tmp_path):
    f = Fake([health(1000, 10), health(2000, 20)])
    a = args(f.url, tmp_path, seconds=6, poll=0.5, body_kb=1, timeout=1)
    threading.Timer(0.8, f.close).start()
    r = smoke.run(a, None)
    assert not r.ok and any("stopped answering" in x for x in r.reasons), r.reasons
