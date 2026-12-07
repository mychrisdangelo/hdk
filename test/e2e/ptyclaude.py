"""Drive a real *interactive* Claude Code in a pseudo-terminal (no tmux needed; nothing installed).

Why interactive: `claude -p` kills background (asyncRewake) hooks at teardown, so DONE · NEXT? and anything that
must outlive one turn only works in a real session. The TUI's screen is noisy, so assertions read the session's
transcript (~/.claude/projects/<cwd slug>/<session_id>.jsonl) and the simulator's state instead; the raw terminal
output is kept in logs/e2e/<name>.pty.log as evidence.

Isolation: `--setting-sources project,local` keeps this Mac's user settings (whose hooks point at a real Tidbyt)
out of the test session; the test's hooks come only from `--settings <file>` (pointing at the simulator).
"""
from __future__ import annotations

import fcntl
import json
import os
import subprocess
import re
import select
import shutil

import struct
import termios
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LOGS = ROOT / "logs" / "e2e"
_LOCAL = Path.home() / ".claude/local/claude"
CLAUDE = os.environ.get("CLAUDE_BIN") or (str(_LOCAL) if _LOCAL.exists() else shutil.which("claude") or "claude")
MODEL = os.environ.get("CLAUDE_E2E_MODEL", "claude-haiku-5-5")
ANSI = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]|\x1b\][^\x07]*\x07|\x1b[()][A-Za-z0-9]|\x1b[=>]|\r")


def log(msg: str) -> None:
    print(f"[e2e {time.strftime('%H:%M:%S')}] {msg}", flush=True)


class ClaudePty:
    def __init__(self, name: str, cwd: Path, settings: dict, permission_mode: str | None = None,
                 model: str = MODEL, cols: int = 160, rows: int = 50):
        LOGS.mkdir(parents=True, exist_ok=True)
        self.name, self.cwd = name, Path(cwd)
        self.settings_file = self.cwd / ".e2e-settings.json"
        self.settings_file.write_text(json.dumps(settings, indent=1))
        self.raw = bytearray()
        self.lock = threading.Lock()
        self.logf = open(LOGS / f"{name}.pty.log", "wb")
        args = [CLAUDE, "--settings", str(self.settings_file), "--setting-sources", "project,local", "--model", model]
        if permission_mode:
            args += ["--permission-mode", permission_mode]
        log(f"{name}: starting {' '.join(args[1:])} in {cwd}")
        # openpty + Popen, not pty.fork(): forking a process that already runs threads (earlier tests' readers) can
        # deadlock the child; Popen starts it safely. The child gets its own session; the pty is its terminal.
        self.fd, slave = os.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        env = dict(os.environ, TERM="xterm-256color", COLUMNS=str(cols), LINES=str(rows))
        env.pop("CLAUDECODE", None)  # we may run inside Claude Code: the child is its own session
        env.pop("CLAUDE_CODE_ENTRYPOINT", None)
        self.proc = subprocess.Popen(args, cwd=self.cwd, env=env, stdin=slave, stdout=slave, stderr=slave,
                                     start_new_session=True, close_fds=True)
        os.close(slave)
        self.pid = self.proc.pid
        self.alive = True
        self.t = threading.Thread(target=self._read, daemon=True)
        self.t.start()

    def _read(self) -> None:
        while self.alive:
            try:
                r, _, _ = select.select([self.fd], [], [], 0.2)
                if not r:
                    continue
                data = os.read(self.fd, 65536)
            except OSError:
                break
            if not data:
                break
            with self.lock:
                self.raw += data
            self.logf.write(data)
            self.logf.flush()
        self.alive = False

    def text(self, since: int = 0) -> str:
        with self.lock:
            s = bytes(self.raw[since:]).decode("utf-8", "replace")
        return ANSI.sub("", s)

    def flat(self, since: int = 0) -> str:
        """Screen text with all whitespace removed (the TUI positions words with cursor moves, not spaces)."""
        return re.sub(r"\s+", "", self.text(since))

    def mark(self) -> int:
        with self.lock:
            return len(self.raw)

    def wait_text(self, pattern: str, timeout: float = 60, since: int = 0) -> str:
        rx = re.compile(pattern, re.I)
        end = time.time() + timeout
        while time.time() < end:
            t = self.text(since)
            m = rx.search(t)
            if m:
                return m.group(0)
            if not self.alive:
                break
            time.sleep(0.2)
        raise AssertionError(f"{self.name}: never saw /{pattern}/ in the terminal (tail: {self.text(since)[-600:]!r})")

    def send(self, s: str) -> None:
        os.write(self.fd, s.encode())

    def submit(self, prompt: str) -> None:
        """Type a prompt, then Enter on its own (typed + \\r together lands as a paste and isn't submitted)."""
        log(f"{self.name}: prompt {prompt[:80]!r}")
        self.send(prompt)
        time.sleep(0.6)
        self.send("\r")

    def start(self, timeout: float = 60) -> None:
        """Get past the folder-trust dialog (if shown) to the input box."""
        end = time.time() + timeout
        trusted = False
        while time.time() < end:
            t = self.flat()  # the TUI draws spaces as cursor moves: match without whitespace
            if not trusted and "Itrustthisfolder" in t:
                # options: "❯ No, exit" (highlighted) / "Yes, I trust this folder" → ↓ then Enter
                log(f"{self.name}: folder-trust dialog → ↓ Yes, I trust this folder → Enter")
                time.sleep(0.5)
                self.send("\x1b[B")
                time.sleep(0.4)
                self.send("\r")
                trusted = True
                mark = self.mark()
                time.sleep(2.0)
                continue
            if "didn'tstartbecausethisfolder" in t:
                raise AssertionError(f"{self.name}: refused the folder trust")
            tail = self.flat(mark if trusted else 0)[-3000:]
            if re.search(r"\?forshortcuts|shift\+tab|bypasspermissions|acceptedits|planmode|automode", tail, re.I):
                time.sleep(1.0)
                log(f"{self.name}: ready")
                return
            time.sleep(0.3)
        raise AssertionError(f"{self.name}: Claude Code never became ready (tail: {self.text()[-800:]!r})")

    def close(self) -> None:
        log(f"{self.name}: closing")
        try:
            self.send("\x03")
            time.sleep(0.3)
            self.send("\x03")
            time.sleep(1.0)
        except OSError:
            pass
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=3)
        self.alive = False
        self.t.join(timeout=2)
        try:
            os.close(self.fd)
        except OSError:
            pass
        self.logf.close()


def menu_go(sim, row: str, tries: int = 24) -> None:
    """Move the PS menu cursor to the row whose id is `row` (rows wrap)."""
    for _ in range(tries):
        if sim.state().get("menu_row") == row:
            return
        sim.press("down")
    raise AssertionError(f"menu row {row!r} not found (at {sim.state().get('menu_row')!r})")


def pick_mode(sim, mode: str) -> None:
    """PS → the session → MODE → `mode` → ✕, as you would on the controller. Back on the screen you came from."""
    sim.press("ps")
    menu_go(sim, "session")
    sim.press("cross")
    menu_go(sim, "mode")
    sim.press("cross")
    menu_go(sim, f"mode:{mode}")
    sim.press("cross")
    s = sim.state()["sessions"][0]
    log(f"picked MODE {mode} on the device: mode={s.get('mode')} mode_next={s.get('mode_next')}")
    sim.press("circle")  # out of the session's level
    sim.press("circle")  # out of the menu


def transcript(cwd: Path, session_id: str) -> list[dict]:
    """The session's transcript lines (Claude Code writes it as the session goes)."""
    real = os.path.realpath(cwd)
    slug = re.sub(r"[^A-Za-z0-9]", "-", real)
    f = Path.home() / ".claude" / "projects" / slug / f"{session_id}.jsonl"
    if not f.exists():
        return []
    out = []
    for line in f.read_text(errors="replace").splitlines():
        try:
            out.append(json.loads(line))
        except ValueError:
            pass
    return out


def assistant_texts(lines: list[dict]) -> list[str]:
    texts = []
    for e in lines:
        if e.get("type") != "assistant":
            continue
        for c in (e.get("message") or {}).get("content") or []:
            if isinstance(c, dict) and c.get("type") == "text":
                texts.append(c["text"])
    return texts


def tool_uses(lines: list[dict]) -> list[dict]:
    uses = []
    for e in lines:
        if e.get("type") != "assistant":
            continue
        for c in (e.get("message") or {}).get("content") or []:
            if isinstance(c, dict) and c.get("type") == "tool_use":
                uses.append(c)
    return uses


def tool_results(lines: list[dict]) -> list[str]:
    res = []
    for e in lines:
        if e.get("type") != "user":
            continue
        for c in (e.get("message") or {}).get("content") or []:
            if isinstance(c, dict) and c.get("type") == "tool_result":
                cc = c.get("content")
                res.append(cc if isinstance(cc, str) else json.dumps(cc))
    return res


def save_evidence(name: str, cwd: Path, session_id: str, sim) -> None:
    LOGS.mkdir(parents=True, exist_ok=True)
    lines = transcript(cwd, session_id) if session_id else []
    (LOGS / f"{name}.transcript.jsonl").write_text("\n".join(json.dumps(x) for x in lines))
    try:
        (LOGS / f"{name}.state.json").write_text(json.dumps(sim.state(), indent=1))
    except Exception as e:  # the sim may be gone
        log(f"{name}: no final state ({e})")
