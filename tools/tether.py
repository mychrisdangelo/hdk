"""USB tether wire protocol v1 (Python side). Mirrors src/core/tether.{h,c} — see that header for the spec.

Used by tools/bridge.py (long-running localhost:8064 ↔ serial) and tools/tb.py (one-shot requests over
serial when no bridge is running). Pure stdlib + pyserial (only for opening real UARTs).
"""
from __future__ import annotations

import base64
import binascii
import logging
import re
import threading
import time
import zlib
from dataclasses import dataclass, field

TETHER_BAUD = 921600  # the Tidbyt's console / USB tether (sdkconfig CONFIG_ESP_CONSOLE_UART_BAUDRATE)

MAGIC = "@TB1 "
CHUNK = 192
log = logging.getLogger("tether")
ANSI = re.compile(r"\x1b\[[0-9;]*m")


def encode(kind: str, tag: int, msg: bytes) -> list[bytes]:
    crc = zlib.crc32(msg) & 0xFFFFFFFF
    n = max(1, -(-len(msg) // CHUNK))
    out = []
    for i in range(n):
        part = msg[i * CHUNK:(i + 1) * CHUNK]
        payload = base64.b64encode(part).decode() if part else "-"
        out.append(f"{MAGIC}{kind} {tag} {i} {n} {crc:08x} {payload}\n".encode())
    return out


def request_msg(method: str, path: str, host: str | None, token: str | None, body: bytes, relayed: bool = False) -> bytes:
    """relayed=True marks a request the bridge took from another machine (METHOD "!POST"): the device treats it
    as a network request (token needed), never as the trusted cable."""
    if relayed:
        method = "!" + method
    clean = lambda s: re.sub(r"\s+", "_", s) if s else "-"  # noqa: E731  (fields are space separated)
    return f"{method} {path} {clean(host)} {clean(token)}\n".encode() + body


def parse_answer(msg: bytes) -> tuple[int, str, bytes]:
    head, _, body = msg.partition(b"\n")
    status, _, ctype = head.decode().partition(" ")
    return int(status), ctype, body


@dataclass
class Event:
    kind: str                 # "msg" | "close" | "reset" | "hello" | "error" | "bad"
    tag: int = 0
    msg_kind: str = ""
    data: bytes = b""
    text: str = ""


@dataclass
class _Slot:
    kind: str
    n: int
    crc: int
    parts: list[bytes] = field(default_factory=list)


class Decoder:
    """Feed lines (str, no newline). Returns an Event for tether lines, None for log lines."""

    LINE = re.compile(r"(Q|A) (\d+) (\d+) (\d+) ([0-9a-f]{8}) (\S+)$")

    def __init__(self) -> None:
        self.slots: dict[tuple[str, int], _Slot] = {}

    def line(self, line: str) -> Event | None:
        i = line.rfind(MAGIC)
        if i < 0:
            return None
        body = line[i + len(MAGIC):].rstrip("\r ")
        if body == "R":
            return Event("reset")
        if body.startswith("HELLO "):
            return Event("hello", text=body[6:])
        if body.startswith("C "):
            return Event("close", tag=int(body[2:]))
        if body.startswith("E "):
            tag, _, reason = body[2:].partition(" ")
            return Event("error", tag=int(tag), text=reason)
        m = self.LINE.match(body)
        if not m:
            return Event("bad", text=f"unparseable: {body[:60]!r}")
        kind, tag, idx, n, crc, payload = m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4)), int(m.group(5), 16), m.group(6)
        key = (kind, tag)
        slot = self.slots.get(key)
        if slot and (slot.crc != crc or slot.n != n):
            self.slots.pop(key)
            slot = None
        if not slot:
            if idx != 0:
                return Event("bad", tag=tag, text="chunk without start")
            slot = self.slots[key] = _Slot(kind, n, crc)
        if idx != len(slot.parts):
            self.slots.pop(key, None)
            return Event("bad", tag=tag, text=f"chunk {idx} but expected {len(slot.parts)} (lost line?)")
        try:
            raw = b"" if payload == "-" and n == 1 else base64.b64decode(payload, validate=True)
        except binascii.Error:
            self.slots.pop(key, None)
            return Event("bad", tag=tag, text="bad base64")
        if idx + 1 < n and len(raw) != CHUNK:
            self.slots.pop(key, None)
            return Event("bad", tag=tag, text="short chunk (line truncated?)")
        slot.parts.append(raw)
        if len(slot.parts) < n:
            return Event("partial", tag=tag)
        self.slots.pop(key)
        data = b"".join(slot.parts)
        if zlib.crc32(data) & 0xFFFFFFFF != crc:
            return Event("bad", tag=tag, text="crc mismatch")
        return Event("msg", tag=tag, msg_kind=kind, data=data)


def open_port(port: str, timeout: float = 0.1):
    """Open the UART without resetting the ESP32 (assert DTR+RTS before open; see tb.py open_serial)."""
    import serial  # pyserial
    s = serial.Serial()
    # The simulator's tether is a pseudo-terminal: macOS ptys refuse 921600 (a non-standard rate, set by ioctl →
    # "Inappropriate ioctl for device"), and the rate means nothing there anyway.
    pty = port.startswith("/dev/ttys") or port.startswith("/dev/pts/")
    s.port, s.baudrate, s.timeout = port, 115200 if pty else TETHER_BAUD, timeout
    s.dtr = True
    s.rts = True
    try:
        s.open()
    except (OSError, serial.SerialException) as e:
        # The simulator's tether is a pseudo-terminal: macOS refuses non-standard rates on a pty (ENOTTY), and a pty
        # has no wire speed anyway. Real USB serial ports never take this path.
        if "Inappropriate ioctl" not in str(e):
            raise
        log.info("%s: %d baud not supported (a pseudo-terminal, e.g. the simulator); opening at 115200", port, TETHER_BAUD)
        s = serial.Serial()
        s.port, s.baudrate, s.timeout = port, 115200, timeout
        s.dtr = True
        s.rts = True
        s.open()
    return s


class Link:
    """One serial connection speaking the tether. A reader thread dispatches answers to waiters by tag
    and passes every non-tether line (device logs) to `on_log`."""

    def __init__(self, ser, on_log=None, on_hello=None) -> None:
        self.ser, self.on_log, self.on_hello = ser, on_log, on_hello
        self.dec = Decoder()
        self.wlock = threading.Lock()
        self.waiters: dict[int, tuple[threading.Event, list]] = {}
        self.wmutex = threading.Lock()
        self.next_tag = int(time.time()) % 100000 * 10  # distinct across bridge restarts
        self.alive = True
        self.hello: str | None = None
        self.hello_evt = threading.Event()
        self.stats = {"tx_lines": 0, "rx_lines": 0, "log_lines": 0, "bad": 0, "answers": 0, "errors": 0}
        self.thread = threading.Thread(target=self._reader, name="tether-rx", daemon=True)
        self.thread.start()

    # -------------------------------------------------------------- tx
    def write_lines(self, lines: list[bytes]) -> None:
        with self.wlock:
            for ln in lines:
                self.ser.write(ln)
            self.ser.flush()
        self.stats["tx_lines"] += len(lines)

    def reset(self, wait: float = 3.0) -> str | None:
        """Tell the device to drop every tether request from a previous bridge; returns its HELLO."""
        self.hello_evt.clear()
        self.write_lines([f"{MAGIC}R\n".encode()])
        return self.hello if self.hello_evt.wait(wait) else None

    def new_tag(self) -> int:
        with self.wmutex:
            self.next_tag += 1
            return self.next_tag

    def send(self, tag: int, msg: bytes) -> tuple[threading.Event, list]:
        w = (threading.Event(), [])
        with self.wmutex:
            self.waiters[tag] = w
        self.write_lines(encode("Q", tag, msg))
        return w

    def cancel(self, tag: int) -> None:
        with self.wmutex:
            self.waiters.pop(tag, None)
        try:
            self.write_lines([f"{MAGIC}C {tag}\n".encode()])
        except Exception as e:  # noqa: BLE001
            log.warning("cancel tag %d failed: %s", tag, e)

    def forget(self, tag: int) -> None:
        with self.wmutex:
            self.waiters.pop(tag, None)

    def request(self, method: str, path: str, body: bytes = b"", host: str | None = None,
                token: str | None = None, timeout: float = 10, relayed: bool = False) -> tuple[int, str, bytes]:
        tag = self.new_tag()
        evt, box = self.send(tag, request_msg(method, path, host, token, body, relayed=relayed))
        if not evt.wait(timeout):
            self.cancel(tag)
            raise TimeoutError(f"{method} {path}: no answer over tether in {timeout}s")
        kind, payload = box[0]
        if kind != "answer":
            raise IOError(f"{method} {path}: {payload}")
        return payload

    def fail_all(self, why: str) -> int:
        with self.wmutex:
            ws, self.waiters = self.waiters, {}
        for evt, box in ws.values():
            box.append(("error", why))
            evt.set()
        return len(ws)

    # -------------------------------------------------------------- rx
    def _deliver(self, tag: int, item) -> None:
        with self.wmutex:
            w = self.waiters.pop(tag, None)
        if w:
            w[1].append(item)
            w[0].set()
        else:
            log.info("answer for tag %d nobody is waiting for (cancelled / previous bridge)", tag)

    def _reader(self) -> None:
        buf = b""
        while self.alive:
            try:
                # read what's there (≥1 byte) instead of waiting for 4096 or the timeout: ~0 latency
                chunk = self.ser.read(max(1, self.ser.in_waiting))
            except Exception as e:  # noqa: BLE001  (USB unplugged → SerialException/OSError)
                log.error("serial read failed: %s", e)
                self.alive = False
                break
            if not chunk:
                continue
            buf += chunk
            *lines, buf = buf.split(b"\n")
            for raw in lines:
                text = ANSI.sub("", raw.decode("utf-8", "replace")).rstrip("\r")
                ev = self.dec.line(text)
                if ev is None:
                    self.stats["log_lines"] += 1
                    if self.on_log and text:
                        self.on_log(text)
                    continue
                self.stats["rx_lines"] += 1
                if ev.kind == "msg" and ev.msg_kind == "A":
                    self.stats["answers"] += 1
                    try:
                        self._deliver(ev.tag, ("answer", parse_answer(ev.data)))
                    except ValueError as e:
                        self._deliver(ev.tag, ("error", f"bad answer: {e}"))
                elif ev.kind == "error":
                    self.stats["errors"] += 1
                    log.warning("device rejected tag %d: %s", ev.tag, ev.text)
                    self._deliver(ev.tag, ("error", f"device: {ev.text}"))
                elif ev.kind == "bad":
                    self.stats["bad"] += 1
                    log.warning("garbled tether line (tag %d): %s", ev.tag, ev.text)
                    if ev.tag:
                        self._deliver(ev.tag, ("error", f"garbled answer: {ev.text}"))
                elif ev.kind == "hello":
                    log.info("device HELLO %s", ev.text)
                    self.hello = ev.text
                    self.hello_evt.set()
                    if self.on_hello:
                        self.on_hello(ev.text)
        self.fail_all("serial link lost")

    def close(self) -> None:
        self.alive = False
        try:
            self.ser.close()
        except Exception:  # noqa: BLE001
            pass
