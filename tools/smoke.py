#!/usr/bin/env python3
"""Post-flash smoke soak: hammer every endpoint of a Tidbyt (or the simulator) for N seconds and check it stayed up.

    python3 tools/tb.py smoke --url http://claude-tidbyt.local --seconds 120     # WiFi (token from .device-token)
    python3 tools/tb.py smoke --url http://127.0.0.1:8064 --seconds 60           # USB, through tools/bridge.py
    python3 tools/smoke.py --url http://127.0.0.1:8064 --seconds 10              # same, without tb.py

Checks, from /api/v1/health polled every --poll seconds:
  * no reboot: uptime_ms only goes up (a crash / watchdog / stack overflow restarts the ESP32);
  * still answering: no run of --max-fail consecutive failed requests;
  * frames still being rendered: device.frames grows between polls (the shell task's loop is alive);
  * floors: device.stack_free_shell >= --stack-floor, heap_internal / heap_min_internal >= --heap-floor
    (fields a target doesn't report, e.g. heap on the simulator, are skipped and listed as n/a).
Traffic (round robin, never anything that changes saved settings): health, state, home, the web pages, the screen,
status hooks of several sessions with --body-kb bodies, a permission prompt that is answered or hung up on,
AskUserQuestion, button presses through every screen, a focus word, malformed and too-deeply-nested bodies (400),
a pairing request that is refused on the controller. Ends with /api/v1/reset (clears the board).

Writes logs/smoke-<time>.json. Exit 0 = pass. Pure standard library.
"""
from __future__ import annotations

import argparse
import json
import logging
import socket
import statistics
import threading
import time
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from pathlib import Path

log = logging.getLogger("smoke")


@dataclass
class Result:
    ok: bool = True
    reasons: list[str] = field(default_factory=list)
    requests: int = 0
    failures: int = 0
    by_status: dict = field(default_factory=dict)
    latency_ms: dict = field(default_factory=dict)  # endpoint -> [ms]
    health: list = field(default_factory=list)      # (t, uptime_ms, frames, stack_free, heap, heap_min)
    not_reported: list = field(default_factory=list)

    def fail(self, why: str) -> None:
        if why not in self.reasons:
            log.error("FAIL: %s", why)
            self.reasons.append(why)
        self.ok = False

    def summary(self) -> dict:
        lat = {k: {"n": len(v), "p50": round(statistics.median(v)), "max": round(max(v))} for k, v in self.latency_ms.items() if v}
        return {"ok": self.ok, "reasons": self.reasons, "requests": self.requests, "failures": self.failures,
                "by_status": self.by_status, "latency_ms": lat, "health": self.health, "not_reported": self.not_reported}


class Client:
    def __init__(self, base: str, token: str | None, timeout: float):
        self.base, self.token, self.timeout = base.rstrip("/"), token, timeout

    def request(self, method: str, path: str, body: bytes | None = None, host: str = "smoke", timeout: float | None = None,
                auth: bool = True) -> tuple[int, bytes]:
        req = urllib.request.Request(self.base + path, data=body, method=method)
        req.add_header("Content-Type", "application/json")
        req.add_header("X-Tidbyt-Host", host)
        if auth and self.token:
            req.add_header("X-Tidbyt-Token", self.token)
        try:
            with urllib.request.urlopen(req, timeout=timeout or self.timeout) as r:
                return r.status, r.read()
        except urllib.error.HTTPError as e:
            return e.code, e.read()


def hook_bodies(i: int, kb: int) -> list[tuple[str, dict]]:
    sid = f"smoke-{i % 4}"
    pad = ("smoke ✓ é漢 " * (kb * 64))[: kb * 1024]
    cwd = f"/Users/smoke/project-{i % 4}"
    return [
        ("/hooks", {"hook_event_name": "SessionStart", "session_id": sid, "cwd": cwd}),
        ("/hooks", {"hook_event_name": "UserPromptSubmit", "session_id": sid, "cwd": cwd, "prompt": pad}),
        ("/hooks", {"hook_event_name": "PreToolUse", "session_id": sid, "cwd": cwd, "tool_name": "Bash",
                    "tool_input": {"command": "echo " + pad, "description": f"Smoke step {i}"}}),
        ("/hooks", {"hook_event_name": "PostToolUse", "session_id": sid, "cwd": cwd, "tool_name": "Bash",
                    "tool_input": {"command": "echo hi"}, "tool_response": {"stdout": pad}}),
        ("/hooks", {"hook_event_name": "Notification", "session_id": sid, "message": "smoke", "notification_type": "idle_prompt"}),
        ("/hooks", {"hook_event_name": "Stop", "session_id": sid, "cwd": cwd}),
    ]


PERMISSION = {"hook_event_name": "PermissionRequest", "session_id": "smoke-p", "cwd": "/Users/smoke/p", "tool_name": "Bash",
              "tool_input": {"command": "ls -la", "description": "List files"},
              "permission_suggestions": [{"type": "addRules", "rules": [{"toolName": "Bash", "ruleContent": "ls -la"}],
                                          "behavior": "allow", "destination": "localSettings"}]}
ASK = {"hook_event_name": "PreToolUse", "session_id": "smoke-q", "tool_name": "AskUserQuestion", "tool_use_id": "t1",
       "tool_input": {"questions": [{"question": "Which one?", "header": "Pick", "multiSelect": False,
                                     "options": [{"label": "A", "description": "a"}, {"label": "B", "description": "b"}]}]}}
PAGES = ["/", "/claude", "/admin", "/status", "/connect.md", "/api/v1/home", "/api/v1/state", "/api/v1/screen.ppm"]
PRESSES = ["ps", "down", "down", "cross", "right", "left", "up", "circle", "circle", "ps", "circle"]


class Soak:
    def __init__(self, c: Client, a: argparse.Namespace):
        self.c, self.a, self.r = c, a, Result()
        self.consecutive = 0
        self.last_health: dict | None = None
        self.lock = threading.Lock()

    def call(self, name: str, method: str, path: str, body: bytes | None = None, expect=(200,), hangup: bool = False,
             **kw) -> tuple[int, bytes] | None:
        """One request. hangup=True: a timeout is the point (a parked prompt the client gives up on), not a failure."""
        t0 = time.time()
        try:
            st, data = self.c.request(method, path, body, **kw)
        except (OSError, socket.timeout) as e:
            if hangup and ("timed out" in str(e) or isinstance(e, socket.timeout)):
                with self.lock:
                    self.r.requests += 1
                    self.r.by_status["hung-up"] = self.r.by_status.get("hung-up", 0) + 1
                return None
            with self.lock:
                self.r.requests += 1
                self.r.failures += 1
                self.consecutive += 1
                n = self.consecutive
            log.warning("%s %s: %s (%d in a row)", method, path, e, n)
            if n >= self.a.max_fail:
                self.r.fail(f"device stopped answering: {n} failed requests in a row (last: {method} {path}: {e})")
            return None
        ms = (time.time() - t0) * 1000
        with self.lock:
            self.consecutive = 0
            self.r.requests += 1
            self.r.by_status[str(st)] = self.r.by_status.get(str(st), 0) + 1
            self.r.latency_ms.setdefault(name, []).append(ms)
        if expect and st not in expect:
            log.warning("%s %s -> %d (expected %s): %s", method, path, st, expect, data[:120])
            if st >= 500 and st != 503:
                self.r.fail(f"{method} {path} answered {st}")
        return st, data

    # ---------------------------------------------------------------- health

    def health(self, t: float) -> None:
        got = self.call("health", "GET", "/api/v1/health")
        if not got:
            return
        st, data = got
        try:
            h = json.loads(data)
        except ValueError:
            self.r.fail(f"health is not JSON: {data[:80]!r}")
            return
        if "uptime_ms" not in h:
            self.r.fail("health without uptime_ms: not authorized? pass --token (WiFi needs the device token)")
            return
        d = h.get("device", {})
        row = [round(t, 1), h["uptime_ms"], d.get("frames"), d.get("stack_free_shell"), d.get("heap_internal"),
               d.get("heap_min_internal")]
        self.r.health.append(row)
        prev = self.last_health
        if prev is not None:
            if h["uptime_ms"] < prev["uptime_ms"]:
                self.r.fail(f"REBOOTED: uptime went {prev['uptime_ms']} -> {h['uptime_ms']} ms")
            pf, f = prev.get("device", {}).get("frames"), d.get("frames")
            if pf is not None and f is not None and f <= pf:
                self.r.fail(f"frames stalled at {f} (the render loop stopped)")
        for key, floor in (("stack_free_shell", self.a.stack_floor), ("heap_internal", self.a.heap_floor),
                           ("heap_min_internal", self.a.heap_floor)):
            v = d.get(key)
            if v is None:
                if key not in self.r.not_reported:
                    self.r.not_reported.append(key)
                    log.info("health has no %s on this target: not checked", key)
            elif v < floor:
                self.r.fail(f"{key} {v} < floor {floor}")
        log.info("health: up %.1fs frames %s stack_free %s heap %s (min %s) sessions %s pending %s",
                 h["uptime_ms"] / 1000, d.get("frames"), d.get("stack_free_shell"), d.get("heap_internal"),
                 d.get("heap_min_internal"), h.get("sessions"), h.get("pending"))
        self.last_health = h

    # ---------------------------------------------------------------- traffic

    def decide(self, i: int) -> None:
        """A prompt that parks; answered with ✕ (even rounds) or hung up on (odd rounds: the client gives up)."""
        body = json.dumps(PERMISSION | {"session_id": f"smoke-p{i % 3}"}).encode()
        if i % 2:
            self.call("decide-hangup", "POST", "/hooks/decide", body, expect=(), timeout=1.0, hangup=True)
            return
        th = threading.Thread(target=self.call, args=("decide", "POST", "/hooks/decide", body),
                              kwargs={"timeout": 8, "hangup": True}, daemon=True)
        th.start()
        time.sleep(0.3)
        self.call("input", "POST", "/api/v1/input", b'{"button":"cross"}', expect=(200, 400, 403, 404))
        th.join(10)

    def round(self, i: int) -> None:
        for path, body in hook_bodies(i, self.a.body_kb):
            self.call("hooks", "POST", path, json.dumps(body).encode(), host=f"smoke-{i % 2}")
        for p in PAGES:
            self.call("pages", "GET", p, expect=(200, 404), timeout=max(self.c.timeout, 15))
        self.decide(i)
        if i % 3 == 0:
            th = threading.Thread(target=self.call, args=("ask", "POST", "/hooks/decide", json.dumps(ASK).encode()),
                                  kwargs={"timeout": 5, "hangup": True}, daemon=True)
            th.start()
            time.sleep(0.3)
            for b in ("down", "cross", "cross"):
                self.call("input", "POST", "/api/v1/input", json.dumps({"button": b}).encode(), expect=(200, 400, 403, 404))
            th.join(8)
        for b in PRESSES:
            self.call("input", "POST", "/api/v1/input", json.dumps({"button": b}).encode(), expect=(200, 400, 403, 404))
        self.call("focus", "POST", "/api/v1/focus", json.dumps({"session_id": f"smoke-{i % 4}", "label": "smoke"}).encode(),
                  expect=(200, 404))
        for bad in (b"not json", b"[" * 40 + b"]" * 40, b'{"hook_event_name":42}'):
            self.call("bad", "POST", "/hooks", bad, expect=(400,))
        if i % 5 == 2:  # pairing overlay, refused on the controller (○)
            self.call("pair", "POST", "/api/v1/pair", json.dumps({"name": "smoke"}).encode(), expect=(202, 409, 429), auth=False)
            time.sleep(0.2)
            self.call("input", "POST", "/api/v1/input", b'{"button":"circle"}', expect=(200, 400, 403, 404))

    def run(self) -> Result:
        log.info("smoke: %s for %ss (token %s, bodies %d KB, floors: stack %d heap %d)", self.c.base, self.a.seconds,
                 "set" if self.c.token else "none", self.a.body_kb, self.a.stack_floor, self.a.heap_floor)
        t0 = time.time()
        self.health(0)
        if not self.r.ok or not self.r.health:
            self.r.fail("no healthy start: is the device/sim at this URL?")
            return self.r
        i, next_poll = 0, t0 + self.a.poll
        while time.time() - t0 < self.a.seconds and self.r.ok:
            self.round(i)
            i += 1
            if time.time() >= next_poll:
                self.health(time.time() - t0)
                next_poll = time.time() + self.a.poll
        time.sleep(0.3)
        self.health(time.time() - t0)
        self.call("reset", "POST", "/api/v1/reset", b"")
        log.info("smoke: %d rounds, %d requests, %d failed, statuses %s -> %s", i, self.r.requests, self.r.failures,
                 self.r.by_status, "PASS" if self.r.ok else "FAIL: " + "; ".join(self.r.reasons))
        return self.r


def parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="smoke", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_args(p)
    return p


def add_args(p: argparse.ArgumentParser) -> None:
    p.add_argument("--url", default="http://127.0.0.1:8064", help="device (http://claude-tidbyt.local), bridge or sim")
    p.add_argument("--token", help="X-Tidbyt-Token (default: $TIDBYT_TOKEN / .device-token via tb.py)")
    p.add_argument("--seconds", type=float, default=60)
    p.add_argument("--poll", type=float, default=2.0, help="seconds between health checks")
    p.add_argument("--body-kb", type=int, default=8, help="size of the big hook fields")
    p.add_argument("--stack-floor", type=int, default=1024, help="min stack_free_shell (bytes)")
    p.add_argument("--heap-floor", type=int, default=12000, help="min internal heap free / ever (bytes)")
    p.add_argument("--max-fail", type=int, default=5, help="consecutive failed requests = device down")
    p.add_argument("--timeout", type=float, default=10)
    p.add_argument("--out", help="JSON report path (default logs/smoke-<time>.json)")


def run(a: argparse.Namespace, token: str | None) -> Result:
    r = Soak(Client(a.url, token, a.timeout), a).run()
    out = Path(a.out) if a.out else Path(__file__).resolve().parent.parent / "logs" / f"smoke-{time.strftime('%Y%m%d-%H%M%S')}.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(r.summary(), indent=1))
    log.info("report -> %s", out)
    return r


def main() -> None:
    import os
    logging.basicConfig(level=logging.INFO, format="%(asctime)s [smoke] %(levelname)s %(message)s", datefmt="%H:%M:%S")
    a = parser().parse_args()
    raise SystemExit(0 if run(a, a.token or os.environ.get("TIDBYT_TOKEN")).ok else 1)


if __name__ == "__main__":
    main()
