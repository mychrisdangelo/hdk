#!/usr/bin/env python3
"""USB tether bridge: serves the Tidbyt's HTTP API on this Mac and carries it over the USB serial cable.

    python3 tools/bridge.py                    # http://127.0.0.1:8064  ↔  auto-detected /dev/cu.usbserial-*
    python3 tools/bridge.py --port /dev/ttys012 --http-port 8065   (e.g. the simulator's --tether pty)
    python3 tools/bridge.py --relay            # also accept other machines on the LAN (opt-in)

Claude Code's hooks point at the bridge exactly as they would at the device over WiFi. The bridge:
  * forwards every request as tether frames and relays the device's answer;
  * holds the HTTP connection open while the device parks a decision, and tells the device (C <tag>) when
    Claude Code hangs up (answered in the terminal), so the prompt disappears from the screen;
  * never blocks Claude Code: if the device is unplugged/rebooting, hooks get `{}` at once;
  * trims huge string fields (file contents, diffs) before they cross the 115200-baud wire;
  * owns the serial port, so it also tees the device's logs to logs/device.log.
"""
from __future__ import annotations

import argparse
import glob
import json
import logging
import os
import select
import socket
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import tether  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
PORT_GLOBS = ["/dev/cu.usbserial-*", "/dev/cu.SLAB_USBtoUART*", "/dev/cu.wchusbserial*"]
log = logging.getLogger("bridge")

DECIDE_TIMEOUT = 290.0  # < Claude Code hook timeout (300s); device answers {} at 240s first
OTHER_TIMEOUT = 20.0
NEXT_TIMEOUT = 3550.0  # DONE · NEXT? poll: < the hook's curl -m 3600; the device answers "" at 3500 s first
VERBATIM_MAX = 32 * 1024  # ExitPlanMode bodies up to this stay whole (core/jsontrim.h JSONTRIM_VERBATIM_MAX)


class Bridge:
    def __init__(self, a: argparse.Namespace) -> None:
        self.a = a
        self.link: tether.Link | None = None
        self.port: str | None = None
        self.device_hello: str | None = None
        self.started = time.time()
        self.stats = {"requests": 0, "parked": 0, "cancelled": 0, "offline_replies": 0, "timeouts": 0,
                      "errors": 0, "compacted_bytes": 0, "reconnects": 0, "refused": 0}
        self.devlog = open(a.device_log, "a", buffering=1) if a.device_log else None

    # ---------------------------------------------------------------- serial lifecycle
    def find_port(self) -> str | None:
        if self.a.port:
            return self.a.port if os.path.exists(self.a.port) else None
        ports = sorted(p for g in PORT_GLOBS for p in glob.glob(g))
        return ports[0] if ports else None

    def on_log(self, line: str) -> None:
        if self.devlog:
            self.devlog.write(f"{time.strftime('%H:%M:%S')} {line}\n")

    def on_hello(self, text: str) -> None:
        if self.device_hello and text != self.device_hello:
            n = self.link.fail_all("device rebooted") if self.link else 0
            log.warning("device rebooted (HELLO %s → %s); released %d waiting request(s)", self.device_hello, text, n)
        self.device_hello = text

    def keep_connected(self) -> None:
        last_missing = 0.0
        while True:
            if self.link and self.link.alive:
                time.sleep(1)
                continue
            if self.link:
                log.error("lost %s; reconnecting", self.port)
                self.link.close()
                self.link = None
                self.stats["reconnects"] += 1
            port = self.find_port()
            if not port:
                if time.time() - last_missing > 30:
                    log.warning("no Tidbyt serial port (%s); hooks answer {} until it appears", self.a.port or PORT_GLOBS)
                    last_missing = time.time()
                time.sleep(2)
                continue
            try:
                ser = tether.open_port(port)
            except Exception as e:  # noqa: BLE001  (busy: tb.py monitor / esptool holding it)
                log.warning("cannot open %s: %s (is `tb.py monitor` or a flash running?)", port, e)
                time.sleep(3)
                continue
            self.port = port
            link = tether.Link(ser, on_log=self.on_log, on_hello=self.on_hello)
            hello = link.reset()
            if hello:
                log.info("tether up on %s (device HELLO %s)", port, hello)
            else:
                log.warning("opened %s but no HELLO within 3s — is the Claude Tidbyt firmware flashed? (will keep trying requests)", port)
            self.link = link

    @property
    def up(self) -> bool:
        return bool(self.link and self.link.alive)

    # ---------------------------------------------------------------- payload trimming
    def compact(self, body: bytes) -> bytes:
        """Truncate long strings (file contents, diffs, tool output). The device only shows short summaries
        and replies never need the trimmed fields, except two tools whose answer echoes the input
        (core/jsontrim.c does the same on WiFi): AskUserQuestion (always whole) and ExitPlanMode (whole up to
        VERBATIM_MAX; a bigger plan is trimmed and the device lets the terminal approve it)."""
        limit = self.a.max_field
        if limit <= 0 or len(body) < limit:
            return body
        try:
            doc = json.loads(body)
        except (ValueError, RecursionError):  # not JSON, or nested past Python's limit: the device answers 400
            return body
        if not isinstance(doc, dict):  # e.g. a bare array: not a hook; pass it through, the device answers 400
            return body

        def walk(v):
            if isinstance(v, str) and len(v) > limit:
                return v[:limit] + f"…[+{len(v) - limit}]"
            if isinstance(v, dict):
                return {k: walk(x) for k, x in v.items()}
            if isinstance(v, list):
                return [walk(x) for x in v]
            return v

        if doc.get("tool_name") == "AskUserQuestion":
            return body  # echoed back verbatim in the answer: never alter it
        if doc.get("tool_name") == "ExitPlanMode":
            if len(body) <= VERBATIM_MAX:
                log.info("ExitPlanMode body %d bytes kept whole (echoed as updatedInput)", len(body))
                return body
            log.warning("ExitPlanMode body %d bytes > %d: trimmed, the plan is approved in the terminal",
                        len(body), VERBATIM_MAX)
        try:
            out = json.dumps(walk(doc), separators=(",", ":")).encode()
        except RecursionError:
            log.warning("hook nested too deep to trim (%d bytes): sent as is", len(body))
            return body
        if len(out) < len(body):
            self.stats["compacted_bytes"] += len(body) - len(out)
            log.info("trimmed hook %d → %d bytes", len(body), len(out))
            return out
        return body

    def record(self, path: str, body: bytes) -> None:
        """--record DIR: keep raw hook bodies (to turn real payloads into fixtures; contains your prompts!)."""
        try:
            ev = json.loads(body).get("hook_event_name", "unknown")
        except ValueError:
            ev = "unparseable"
        self.stats["recorded"] = self.stats.get("recorded", 0) + 1
        f = Path(self.a.record) / f"{self.stats['recorded']:04d}-{ev}{'-decide' if path.endswith('decide') else ''}.json"
        f.write_bytes(body)
        log.info("recorded %s", f.name)

    def health(self) -> dict:
        d = {"bridge": True, "port": self.port, "device": self.up, "device_hello": self.device_hello,
             "uptime_s": round(time.time() - self.started), "relay": self.a.relay, **self.stats}
        if self.link:
            d["link"] = dict(self.link.stats)
            d["waiting"] = len(self.link.waiters)
        return d


LOOPBACK = {"127.0.0.1", "::1", "::ffff:127.0.0.1"}


def guard(method: str, client_ip: str, headers, http_port: int, relay: bool) -> str | None:
    """Why this request must be refused, or None. Stops web pages in the user's browser from driving the Tidbyt
    through the bridge (CSRF), and DNS rebinding:
      - Host must be this bridge by its loopback name (a rebinding page arrives with its own hostname). Relay
        clients from other machines may use the Mac's LAN name: they are never trusted anyway.
      - Origin, when a browser sends one, must be this same bridge (the page the bridge serves itself).
      - POST bodies must say Content-Type: application/json, which a cross-site page cannot send without a CORS
        preflight, and the bridge never answers preflights (no OPTIONS handler)."""
    host = (headers.get("Host") or "").strip().lower()
    local = client_ip in LOOPBACK
    ok_hosts = {f"{h}{port}" for h in ("127.0.0.1", "localhost", "[::1]") for port in (f":{http_port}", "")}
    if local and host not in ok_hosts:
        return f"Host {host!r} is not this bridge (DNS rebinding?)"
    origin = (headers.get("Origin") or "").strip().lower()
    if origin and origin != f"http://{host}":
        return f"cross-site request from Origin {origin!r}"
    if method == "POST":
        ctype = (headers.get("Content-Type") or "").split(";", 1)[0].strip().lower()
        if ctype != "application/json":
            return f"POST needs Content-Type: application/json (got {ctype or 'none'!r})"
    if not local and not relay:
        return f"client {client_ip} is not on this Mac"
    return None


def make_handler(br: Bridge):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        server_version = "claude-tidbyt-bridge/1"

        def log_message(self, fmt, *args):  # route http.server's access log through logging
            log.debug("%s " + fmt, self.client_address[0], *args)

        def reply(self, status: int, ctype: str, body: bytes) -> None:
            try:
                self.send_response(status)
                self.send_header("Content-Type", ctype)
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(body)
            except OSError as e:
                log.info("client went away before the reply: %s", e)
            self.close_connection = True

        def client_gone(self) -> bool:
            try:
                r, _, _ = select.select([self.connection], [], [], 0)
                return bool(r) and self.connection.recv(1, socket.MSG_PEEK) == b""
            except OSError:
                return True

        def hook_fallback(self, path: str) -> None:
            """No answer from the device: {} for hooks (Claude Code carries on); an empty text for the
            DONE · NEXT? poll (its one-liner wakes Claude only on a non-empty answer)."""
            if path == "/hooks/next":
                return self.reply(200, "text/plain", b"")
            return self.reply(200, "application/json", b"{}")

        def handle_any(self, method: str) -> None:
            t0 = time.time()
            n = int(self.headers.get("Content-Length") or 0)
            body = self.rfile.read(n) if n else b""
            path = self.path.split("?", 1)[0]
            is_hook = path.startswith("/hooks")
            br.stats["requests"] += 1
            client_ip = self.client_address[0]
            why = guard(method, client_ip, self.headers, br.a.http_port, br.a.relay)
            if why:
                br.stats["refused"] += 1
                log.warning("refused %s %s from %s: %s", method, path, client_ip, why)
                return self.reply(403, "application/json", json.dumps({"error": "refused by the bridge", "why": why}).encode())
            relayed = client_ip not in LOOPBACK  # another machine (--relay): the device treats it like WiFi
            if path == "/bridge/health":
                return self.reply(200, "application/json", json.dumps(br.health()).encode())
            if not br.up:
                br.stats["offline_replies"] += 1
                log.info("%s %s while device offline → %s", method, path, "{}" if is_hook else "503")
                if is_hook:
                    return self.hook_fallback(path)
                return self.reply(503, "application/json", b'{"error":"tidbyt not connected","bridge":true}')
            if is_hook and br.a.record:
                br.record(path, body)
            if is_hook:
                body = br.compact(body)
            link = br.link
            tag = link.new_tag()
            msg = tether.request_msg(method, path, self.headers.get("X-Tidbyt-Host"), self.headers.get("X-Tidbyt-Token"), body,
                                     relayed=relayed)
            evt, box = link.send(tag, msg)
            log.info("→ tag %d %s %s host=%s%s (%d bytes, %d lines)", tag, method, path,
                     self.headers.get("X-Tidbyt-Host") or "-", f" RELAYED from {client_ip} (untrusted)" if relayed else "",
                     len(body), -(-len(msg) // tether.CHUNK))
            deadline = t0 + {"/hooks/decide": DECIDE_TIMEOUT, "/hooks/next": NEXT_TIMEOUT}.get(path, OTHER_TIMEOUT)
            parked_logged = False
            while not evt.wait(0.25):
                if not parked_logged and time.time() - t0 > 2:
                    br.stats["parked"] += 1
                    parked_logged = True
                    log.info("tag %d waiting for a button press on the Tidbyt…", tag)
                if self.client_gone():
                    br.stats["cancelled"] += 1
                    log.info("tag %d: Claude Code hung up (answered elsewhere?) → cancel on device", tag)
                    link.cancel(tag)
                    return
                if time.time() > deadline:
                    br.stats["timeouts"] += 1
                    log.warning("tag %d: no answer in %.0fs", tag, time.time() - t0)
                    link.cancel(tag)
                    return self.hook_fallback(path) if is_hook else self.reply(504, "application/json", b'{"error":"device timeout"}')
            kind, payload = box[0]
            if kind != "answer":
                br.stats["errors"] += 1
                log.warning("tag %d failed: %s", tag, payload)
                if is_hook:
                    return self.hook_fallback(path)  # never block Claude Code
                return self.reply(502, "application/json", json.dumps({"error": payload}).encode())
            status, ctype, data = payload
            log.info("← tag %d %d %s (%d bytes) in %.0fms", tag, status, ctype, len(data), (time.time() - t0) * 1000)
            self.reply(status, ctype, data)

        def do_GET(self):
            self.handle_any("GET")

        def do_POST(self):
            self.handle_any("POST")

    return Handler


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial device (default: auto-detect the Tidbyt's USB serial)")
    ap.add_argument("--http-port", type=int, default=8064)
    ap.add_argument("--listen", default="127.0.0.1")
    ap.add_argument("--relay", action="store_true", help="listen on all interfaces so other machines on the LAN can connect")
    ap.add_argument("--max-field", type=int, default=1024, help="trim hook strings longer than this (0 = never)")
    ap.add_argument("--log", default=str(ROOT / "logs" / "bridge.log"))
    ap.add_argument("--device-log", default=str(ROOT / "logs" / "device.log"))
    ap.add_argument("--record", metavar="DIR", help="save every raw hook body to DIR (private: contains prompts)")
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()
    if a.relay:
        a.listen = "0.0.0.0"
    if a.record:
        Path(a.record).mkdir(parents=True, exist_ok=True)

    Path(a.log).parent.mkdir(parents=True, exist_ok=True)
    fmt = logging.Formatter("%(asctime)s [%(name)s] %(levelname)s %(message)s", "%H:%M:%S")
    root = logging.getLogger()
    root.setLevel(logging.DEBUG if a.verbose else logging.INFO)
    for h in (logging.StreamHandler(sys.stderr), logging.FileHandler(a.log)):
        h.setFormatter(fmt)
        root.addHandler(h)

    br = Bridge(a)
    threading.Thread(target=br.keep_connected, name="serial", daemon=True).start()
    srv = ThreadingHTTPServer((a.listen, a.http_port), make_handler(br))
    srv.daemon_threads = True
    log.info("bridge listening on http://%s:%d (serial %s)%s", a.listen, a.http_port, a.port or "auto",
             " — LAN RELAY ON: other machines can reach the Tidbyt, as untrusted network clients (they need a paired"
             " computer's token, exactly like WiFi)" if a.relay else "")
    print(f"bridge ready http://{a.listen}:{a.http_port}", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        log.info("bridge stopping")
    finally:
        if br.link:
            br.link.close()


if __name__ == "__main__":
    main()
