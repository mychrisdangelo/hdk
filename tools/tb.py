#!/usr/bin/env python3
"""tb — the one dev CLI for the Claude Tidbyt project.

Every Claude Code skill in .claude/skills/ shells out to this file so there is
exactly one code path for building, flashing, monitoring and finding the
device. Everything it does is logged to stderr and to logs/tb.log.

Usage:
  python3 tools/tb.py doctor
  python3 tools/tb.py deps                      # patch+integrate BTstack into Bluepad32 (idempotent)
  python3 tools/tb.py build   [--env tidbyt] [--project spikes/s1-bluepad32]
  python3 tools/tb.py flash   [--env tidbyt] [--project spikes/s1-bluepad32]
  python3 tools/tb.py monitor [--seconds 15] [--no-reset] [--grep PATTERN]
  python3 tools/tb.py ip      [--seconds 20]
  python3 tools/tb.py backup
  python3 tools/tb.py restore --image backups/<file>.bin --yes
  python3 tools/tb.py test    [unit|integration|e2e|device|all]   # e2e = real claude -p (spends tokens)
  python3 tools/tb.py sim
  python3 tools/tb.py screen  [--host IP | --serial] [--scale 10]  # live 64x32 frame -> logs/screen-*.png
  python3 tools/tb.py health  [--host IP | --serial]
  python3 tools/tb.py png     test/golden/*.ppm          # view golden frames as PNG
  python3 tools/tb.py hooks   [--url U] [--host NAME] [--token]   # Claude Code hooks block

Config: copy .env.example to .env (gitignored) for WiFi credentials etc.
Override the serial port with TIDBYT_PORT=/dev/cu.xxx.
"""
from __future__ import annotations

import argparse
import datetime as dt
import glob
import logging
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOG_DIR = ROOT / "logs"
BACKUP_DIR = ROOT / "backups"
DEFAULT_ENV = "tidbyt"  # Gen1 — confirmed from GPIO map in boot log 2026-12-06
MDNS_HOST = "claude-tidbyt.local"
PORT_GLOBS = ["/dev/cu.usbserial-*", "/dev/cu.SLAB_USBtoUART*", "/dev/cu.wchusbserial*"]
ANSI = re.compile(r"\x1b\[[0-9;]*m")

log = logging.getLogger("tb")


def setup_logging() -> None:
    LOG_DIR.mkdir(exist_ok=True)
    fmt = logging.Formatter("%(asctime)s [tb] %(levelname)s %(message)s", "%H:%M:%S")
    err = logging.StreamHandler(sys.stderr)
    err.setFormatter(fmt)
    fh = logging.FileHandler(LOG_DIR / "tb.log")
    fh.setFormatter(fmt)
    log.addHandler(err)
    log.addHandler(fh)
    log.setLevel(logging.INFO)


# ---------------------------------------------------------------- helpers

def load_dotenv() -> dict[str, str]:
    """Merge .env into a copy of os.environ (real env wins)."""
    env = dict(os.environ)
    path = ROOT / ".env"
    if not path.exists():
        log.info(".env not found (copy .env.example to .env to set WiFi creds)")
        return env
    loaded = []
    for line in path.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        k, v = line.split("=", 1)
        k, v = k.strip(), v.strip().strip("'\"")
        if k not in os.environ:
            env[k] = v
            loaded.append(k)
    log.info("loaded .env keys: %s", ", ".join(loaded) or "(none)")
    return env


def find_port() -> str:
    if os.environ.get("TIDBYT_PORT"):
        log.info("using TIDBYT_PORT=%s", os.environ["TIDBYT_PORT"])
        return os.environ["TIDBYT_PORT"]
    ports = sorted(p for g in PORT_GLOBS for p in glob.glob(g))
    if not ports:
        log.error("no Tidbyt serial port found (looked for %s). Is USB connected?", PORT_GLOBS)
        sys.exit(2)
    if len(ports) > 1:
        log.warning("multiple serial ports %s; using %s (set TIDBYT_PORT to choose)", ports, ports[0])
    log.info("serial port: %s", ports[0])
    return ports[0]


def run(cmd: list[str], env: dict[str, str] | None = None, check: bool = True) -> int:
    log.info("$ %s", " ".join(cmd))
    t0 = time.time()
    rc = subprocess.call(cmd, cwd=ROOT, env=env)
    log.info("exit %d after %.1fs: %s", rc, time.time() - t0, cmd[0])
    if check and rc != 0:
        log.error("FAILED: %s", " ".join(cmd))
        sys.exit(rc)
    return rc


def open_serial(port: str, timeout: float = 0.2):
    """Open the UART WITHOUT resetting the ESP32.

    The auto-reset circuit pulls EN low only when RTS and DTR disagree; pyserial's default
    open (both deasserted then toggled) reboots the board on macOS. Asserting both lines
    *before* open keeps it running (verified 2026-12-06 on the Gen1 CP210x/CH34x bridge).
    """
    import serial
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, timeout
    s.dtr = True
    s.rts = True
    s.open()
    return s


def capture_serial(seconds: float, reset: bool, port: str) -> list[str]:
    """Read the device's UART for `seconds`. Optionally pulse EN to reboot into the app."""
    try:
        import serial  # pyserial ships with PlatformIO/esptool
    except ImportError:
        log.error("pyserial missing: pip3 install pyserial")
        sys.exit(2)
    LOG_DIR.mkdir(exist_ok=True)
    out = LOG_DIR / f"serial-{dt.datetime.now():%Y%m%d-%H%M%S}.log"
    lines: list[str] = []
    with open_serial(port) as s:
        if reset:
            log.info("rebooting device via RTS (DTR low keeps it out of the bootloader)")
            s.dtr = False
            s.rts = True
            time.sleep(0.1)
            s.rts = False
        else:
            log.info("attaching without reset")
        buf = b""
        end = time.time() + seconds
        while time.time() < end:
            buf += s.read(4096)
    text = ANSI.sub("", buf.decode("utf-8", "replace"))
    lines = [l.rstrip("\r") for l in text.split("\n")]
    out.write_text("\n".join(lines))
    log.info("captured %d lines (%d bytes) in %.0fs -> %s", len(lines), len(buf), seconds, out.relative_to(ROOT))
    return lines


# ---------------------------------------------------------------- commands

def project_args(a: argparse.Namespace) -> list[str]:
    if not getattr(a, "project", None):
        return []
    d = ROOT / a.project
    if not (d / "platformio.ini").exists():
        log.error("no platformio.ini in %s", d)
        sys.exit(2)
    log.info("project dir: %s", a.project)
    return ["-d", str(d)]


def cmd_doctor(_: argparse.Namespace) -> None:
    ok = True
    for tool in ["pio", "esptool.py", "python3", "git"]:
        path = shutil.which(tool)
        log.info("%-11s %s", tool, path or "MISSING")
        ok &= bool(path)
    subs = subprocess.run(["git", "submodule", "status"], cwd=ROOT, capture_output=True, text=True).stdout
    missing = [l.split()[1] for l in subs.splitlines() if l.startswith("-")]
    if missing:
        log.warning("uninitialised submodules: %s (run: git submodule update --init --recursive)", missing)
        ok = False
    else:
        log.info("submodules  ok")
    log.info(".env        %s", "present" if (ROOT / ".env").exists() else "missing (cp .env.example .env)")
    backups = sorted(BACKUP_DIR.glob("*.bin"))
    log.info("backups     %s", [b.name for b in backups] or "NONE — run `tb.py backup` before first flash!")
    ports = sorted(p for g in PORT_GLOBS for p in glob.glob(g))
    log.info("ports       %s", ports or "none (device not connected?)")
    log.info("doctor: %s", "OK" if ok else "problems found (see above)")
    sys.exit(0 if ok else 1)


BP32 = ROOT / "external" / "bluepad32"


def cmd_deps(_: argparse.Namespace) -> None:
    """Bluepad32 needs BTstack patched and copied in as an ESP-IDF component. Idempotent."""
    btstack = BP32 / "external" / "btstack"
    if not (btstack / "port" / "esp32" / "integrate_btstack.py").exists():
        log.info("bluepad32/btstack submodules missing; initialising")
        run(["git", "submodule", "update", "--init", "--recursive", "--depth", "1"])
    for patch in sorted((BP32 / "external" / "patches").glob("*.patch")):
        applied = subprocess.call(["git", "apply", "--reverse", "--check", str(patch)], cwd=btstack,
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) == 0
        if applied:
            log.info("btstack patch already applied: %s", patch.name)
        else:
            rc = subprocess.call(["git", "apply", str(patch)], cwd=btstack)
            if rc != 0:
                log.error("failed to apply btstack patch %s", patch.name)
                sys.exit(rc)
            log.info("applied btstack patch: %s", patch.name)
    comp = BP32 / "src" / "components" / "btstack"
    if comp.exists():
        log.info("btstack component already integrated: %s", comp.relative_to(ROOT))
    else:
        log.info("integrating btstack as component -> %s", comp.relative_to(ROOT))
        env = dict(os.environ, IDF_PATH="../../../../src")
        rc = subprocess.call([sys.executable, "integrate_btstack.py"], cwd=btstack / "port" / "esp32", env=env)
        if rc != 0 or not comp.exists():
            log.error("integrate_btstack.py failed (rc=%d)", rc)
            sys.exit(rc or 1)
        log.info("btstack integrated OK")
    log.info("deps OK")


def cmd_build(a: argparse.Namespace) -> None:
    env = load_dotenv()
    for k in ["TIDBYT_WIFI_SSID", "TIDBYT_WIFI_PASSWORD", "TIDBYT_REMOTE_URL"]:
        env.setdefault(k, "")
    proj = project_args(a)
    run(["pio", "run", "-e", a.env] + proj, env=env)
    elf = (ROOT / a.project if a.project else ROOT) / ".pio" / "build" / a.env / "firmware.bin"
    if elf.exists():
        log.info("firmware: %s (%d KiB)", elf.relative_to(ROOT), elf.stat().st_size // 1024)
    log.info("build OK (env=%s)", a.env)


def cmd_flash(a: argparse.Namespace) -> None:
    if not list(BACKUP_DIR.glob("*.bin")) and not a.no_backup_check:
        log.error("no stock backup in backups/ — run `tb.py backup` first (or pass --no-backup-check)")
        sys.exit(2)
    env = load_dotenv()
    if not env.get("TIDBYT_WIFI_SSID"):
        log.warning("TIDBYT_WIFI_SSID unset — device will boot without WiFi")
    for k in ["TIDBYT_WIFI_SSID", "TIDBYT_WIFI_PASSWORD", "TIDBYT_REMOTE_URL"]:
        env.setdefault(k, "")
    port = find_port()
    run(["pio", "run", "-e", a.env, "-t", "upload", "--upload-port", port] + project_args(a), env=env)
    log.info("flash OK (env=%s, port=%s). Tip: `tb.py monitor` to watch it boot", a.env, port)


def cmd_monitor(a: argparse.Namespace) -> None:
    lines = capture_serial(a.seconds, reset=not a.no_reset, port=find_port())
    pat = re.compile(a.grep) if a.grep else None
    shown = [l for l in lines if (pat.search(l) if pat else True)]
    print("\n".join(shown))
    errors = [l for l in lines if re.match(r"^E \(\d+\)", l) or "Guru Meditation" in l or "abort()" in l]
    log.info("monitor: %d lines shown, %d error lines", len(shown), len(errors))
    for e in errors[:20]:
        log.warning("device error: %s", e)


def cmd_ip(a: argparse.Namespace) -> None:
    # 1) mDNS — works once our firmware advertises claude-tidbyt.local
    try:
        ip = socket.gethostbyname(MDNS_HOST)
        log.info("mDNS %s -> %s", MDNS_HOST, ip)
        print(ip)
        return
    except OSError:
        log.info("mDNS %s not resolvable; falling back to serial boot log", MDNS_HOST)
    # 2) serial — ESP-IDF logs "sta ip: x.x.x.x" / "got ip:x.x.x.x"
    lines = capture_serial(a.seconds, reset=True, port=find_port())
    rx = re.compile(r"(?:sta ip|got ip)[:\s]+(\d+\.\d+\.\d+\.\d+)", re.I)
    for l in lines:
        m = rx.search(l)
        if m:
            log.info("found IP in boot log: %s (line: %s)", m.group(1), l.strip())
            print(m.group(1))
            return
    log.error("no IP found in %ss of boot log — is WiFi configured? Try `tb.py monitor --grep wifi`", a.seconds)
    sys.exit(1)


def cmd_backup(_: argparse.Namespace) -> None:
    BACKUP_DIR.mkdir(exist_ok=True)
    out = BACKUP_DIR / f"flash-{dt.datetime.now():%Y%m%d-%H%M%S}.bin"
    run(["esptool.py", "--port", find_port(), "--baud", "921600", "read_flash", "0", "0x800000", str(out)])
    log.info("backup written: %s (%d bytes). NOTE: contains device WiFi creds/keys — never commit.", out, out.stat().st_size)


def cmd_restore(a: argparse.Namespace) -> None:
    img = Path(a.image)
    if not img.exists():
        log.error("image not found: %s", img)
        sys.exit(2)
    if not a.yes:
        log.error("restore overwrites the entire 8MB flash; re-run with --yes to confirm")
        sys.exit(2)
    run(["esptool.py", "--port", find_port(), "--baud", "921600", "write_flash", "0", str(img)])
    log.info("restore OK from %s", img)


def cmd_test(a: argparse.Namespace) -> None:
    ini = (ROOT / "platformio.ini").read_text()
    results: dict[str, str] = {}
    if a.suite in ("unit", "all"):
        if "[env:native]" in ini:
            results["unit"] = "pass" if run(["pio", "test", "-e", "native"], check=False) == 0 else "FAIL"
        else:
            results["unit"] = "not yet set up (Phase 1: add [env:native])"
    if a.suite in ("integration", "all"):
        itest = ROOT / "test" / "integration"
        if itest.exists():
            results["integration"] = "pass" if run([sys.executable, "-m", "pytest", "-q", str(itest)], check=False) == 0 else "FAIL"
        else:
            results["integration"] = "not yet set up (Phase 2: test/integration)"
    if a.suite == "e2e":
        results["e2e"] = "pass" if run([sys.executable, "-m", "pytest", "-q", str(ROOT / "test" / "e2e")], check=False) == 0 else "FAIL"
    if a.suite in ("device", "all") and a.suite == "device":
        results["device"] = "pass" if run(["pio", "test", "-e", DEFAULT_ENV, "--upload-port", find_port()], check=False) == 0 else "FAIL"
    for k, v in results.items():
        log.info("test %-12s %s", k, v)
    sys.exit(1 if "FAIL" in results.values() else 0)


def cmd_sim(a: argparse.Namespace) -> None:
    """Build and run the simulator. Extra args pass through: --port --listen --token --timeout-ms --term"""
    run(["pio", "run", "-e", "sim"])
    sim = ROOT / ".pio" / "build" / "sim" / "program"
    LOG_DIR.mkdir(exist_ok=True)
    args = [str(sim)] + a.sim_args
    log.info("exec %s", " ".join(args))
    os.chdir(ROOT)
    os.execv(str(sim), args)

def try_host(host: str | None) -> str | None:
    """Explicit --host, else mDNS; None if the device isn't reachable over the network."""
    if host:
        return host
    try:
        ip = socket.gethostbyname(MDNS_HOST)
        log.info("mDNS %s -> %s", MDNS_HOST, ip)
        return ip
    except OSError:
        log.info("mDNS %s not resolvable", MDNS_HOST)
        return None


def serial_command(cmd: str, prefix: str, timeout: float = 4.0) -> str:
    """Send a console command over USB serial (no reboot) and return the first line starting with prefix."""
    port = find_port()
    with open_serial(port, timeout=0.1) as ser:
        ser.reset_input_buffer()
        ser.write(b"\r\n" + cmd.encode() + b"\r\n")
        log.info("serial> %s", cmd)
        buf, end = b"", time.time() + timeout
        while time.time() < end:
            buf += ser.read(16384)
            text = ANSI.sub("", buf.decode("utf-8", "replace"))
            for line in text.splitlines():
                if line.startswith(prefix) and (line.endswith("=") or line.endswith("}") or len(line) > 8000):
                    return line
        log.error("no '%s' reply over serial within %.0fs (is the firmware's console running?)", prefix.strip(), timeout)
        sys.exit(1)


def write_png(path: Path, w: int, h: int, rgb: bytes) -> None:
    """Minimal PNG writer (no Pillow dependency)."""
    import struct, zlib
    raw = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t: bytes, d: bytes) -> bytes:
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def serial_screen(attempts: int = 4) -> tuple[bytes, int, int]:
    """Collect the chunked SCR frame; tolerate interleaved log lines; merge chunks across retries."""
    import base64, binascii
    chunks: dict[int, bytes] = {}
    w = h = total = n = 0
    rx = re.compile(r"SCR (\d+) ([A-Za-z0-9+/=]+)$")
    for attempt in range(1, attempts + 1):
        with open_serial(find_port(), timeout=0.1) as ser:
            ser.reset_input_buffer()
            ser.write(b"\r\nscreen\r\n")
            log.info("serial> screen (attempt %d)", attempt)
            buf, end = b"", time.time() + 5
            while time.time() < end and b"SCREND" not in buf:
                buf += ser.read(16384)
        for line in ANSI.sub("", buf.decode("utf-8", "replace")).splitlines():
            line = line.strip()
            if line.startswith("SCRBEGIN "):
                _, w, h, total, n = line.split()
                w, h, total, n = int(w), int(h), int(total), int(n)
                continue
            m = rx.match(line)
            if not m or not n:
                continue
            idx = int(m.group(1))
            expect = min(96, total - idx * 96)
            try:
                raw = base64.b64decode(m.group(2), validate=True)
            except binascii.Error:
                continue
            if len(raw) == expect:
                chunks[idx] = raw
        missing = [i for i in range(n)] if not n else [i for i in range(n) if i not in chunks]
        log.info("attempt %d: %d/%d chunks valid", attempt, n - len(missing) if n else 0, n)
        if n and not missing:
            rgb = b"".join(chunks[i] for i in range(n))
            log.info("serial frame %dx%d (%d bytes) OK", w, h, len(rgb))
            return rgb, w, h
    log.error("could not collect a complete frame over serial after %d attempts", attempts)
    sys.exit(1)


def grab_frame(a: argparse.Namespace) -> tuple[int, int, bytes, str]:
    import base64, urllib.request
    host = None if a.serial else try_host(a.host)
    if host:
        url = f"http://{host}/api/v1/screen.ppm"
        t0 = time.time()
        try:
            data = urllib.request.urlopen(url, timeout=5).read()
            log.info("GET %s -> %d bytes in %.0fms", url, len(data), (time.time() - t0) * 1000)
            parts = data.split(b"\n", 3)
            w, h = map(int, parts[1].split())
            return w, h, parts[3], "http"
        except OSError as e:
            log.warning("HTTP screen grab failed (%s); falling back to serial", e)
    rgb, w, h = serial_screen()
    return int(w), int(h), rgb, "serial"


def save_scaled_png(out: Path, w: int, h: int, rgb: bytes, s: int) -> None:
    big = bytearray()
    for y in range(h * s):
        row = rgb[(y // s) * w * 3:(y // s + 1) * w * 3]
        for x in range(w):
            big += row[x * 3:x * 3 + 3] * s
    write_png(out, w * s, h * s, bytes(big))


def cmd_png(a: argparse.Namespace) -> None:
    """Convert 64x32 PPM(s) (e.g. test/golden/*.ppm) to scaled PNGs in logs/."""
    LOG_DIR.mkdir(exist_ok=True)
    for f in a.ppm:
        data = Path(f).read_bytes()
        parts = data.split(b"\n", 3)
        if parts[0] != b"P6":
            log.error("%s: not a P6 PPM", f); sys.exit(1)
        w, h = map(int, parts[1].split())
        out = LOG_DIR / (Path(f).stem + ".png")
        save_scaled_png(out, w, h, parts[3], a.scale)
        log.info("%s -> %s", f, out.relative_to(ROOT))
        print(out)


def cmd_screen(a: argparse.Namespace) -> None:
    w, h, rgb, via = grab_frame(a)
    s = a.scale
    LOG_DIR.mkdir(exist_ok=True)
    out = LOG_DIR / f"screen-{dt.datetime.now():%Y%m%d-%H%M%S}.png"
    save_scaled_png(out, w, h, rgb, s)
    lit = sum(1 for i in range(0, len(rgb), 3) if max(rgb[i:i + 3]) > 40)
    log.info("screen via %s saved -> %s (%dx%d, %d/%d pixels lit >40)", via, out.relative_to(ROOT), w * s, h * s, lit, w * h)
    print(out)


def cmd_health(a: argparse.Namespace) -> None:
    import json, urllib.request
    host = None if a.serial else try_host(a.host)
    if host:
        try:
            body = urllib.request.urlopen(f"http://{host}/api/v1/health", timeout=5).read().decode()
            log.info("health via http %s", host)
            print(json.dumps(json.loads(body), indent=2))
            return
        except OSError as e:
            log.warning("HTTP health failed (%s); falling back to serial", e)
    line = serial_command("health", "HEALTH ")
    log.info("health via serial")
    print(json.dumps(json.loads(line[len("HEALTH "):]), indent=2))


STATUS_EVENTS = ["SessionStart", "UserPromptSubmit", "Notification", "Stop", "SubagentStart", "SubagentStop"]
TOOL_STATUS_EVENTS = ["PreToolUse", "PostToolUse", "PostToolUseFailure"]


def hooks_config(base: str, host: str, token: bool, decide_timeout: int = 300) -> dict:
    """Claude Code `hooks` block pointing at a Tidbyt (device, sim or USB bridge).

    /hooks          status events, always answered immediately with {}
    /hooks/decide   PermissionRequest + PreToolUse(AskUserQuestion): held until a button press
    """
    base = base.rstrip("/")

    def h(path: str, timeout: int) -> dict:
        d = {"type": "http", "url": base + path, "timeout": timeout, "headers": {"X-Tidbyt-Host": host}}
        if token:
            d["headers"]["X-Tidbyt-Token"] = "$TIDBYT_TOKEN"
            d["allowedEnvVars"] = ["TIDBYT_TOKEN"]
        return d

    hooks: dict = {ev: [{"hooks": [h("/hooks", 5)]}] for ev in STATUS_EVENTS}
    for ev in TOOL_STATUS_EVENTS:
        hooks[ev] = [{"matcher": "*", "hooks": [h("/hooks", 5)]}]
    hooks["PreToolUse"].append({"matcher": "AskUserQuestion", "hooks": [h("/hooks/decide", decide_timeout)]})
    hooks["PermissionRequest"] = [{"matcher": "*", "hooks": [h("/hooks/decide", decide_timeout)]}]
    hooks["SessionEnd"] = [{"hooks": [h("/hooks", 2)]}]
    return {"hooks": hooks}


def cmd_hooks(a: argparse.Namespace) -> None:
    import json
    cfg = hooks_config(a.url, a.host or socket.gethostname().split(".")[0], a.token)
    log.info("hooks for %s (host label %s, token=%s)", a.url, a.host or socket.gethostname().split(".")[0], a.token)
    print(json.dumps(cfg, indent=2))


def main() -> None:
    setup_logging()
    p = argparse.ArgumentParser(prog="tb", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("doctor").set_defaults(fn=cmd_doctor)
    sub.add_parser("deps").set_defaults(fn=cmd_deps)
    b = sub.add_parser("build"); b.add_argument("--env", default=DEFAULT_ENV); b.add_argument("--project")
    b.set_defaults(fn=cmd_build)
    f = sub.add_parser("flash"); f.add_argument("--env", default=DEFAULT_ENV); f.add_argument("--project")
    f.add_argument("--no-backup-check", action="store_true"); f.set_defaults(fn=cmd_flash)
    m = sub.add_parser("monitor"); m.add_argument("--seconds", type=float, default=15)
    m.add_argument("--no-reset", action="store_true"); m.add_argument("--grep"); m.set_defaults(fn=cmd_monitor)
    i = sub.add_parser("ip"); i.add_argument("--seconds", type=float, default=20); i.set_defaults(fn=cmd_ip)
    sub.add_parser("backup").set_defaults(fn=cmd_backup)
    r = sub.add_parser("restore"); r.add_argument("--image", required=True)
    r.add_argument("--yes", action="store_true"); r.set_defaults(fn=cmd_restore)
    t = sub.add_parser("test"); t.add_argument("suite", nargs="?", default="all",
                                               choices=["unit", "integration", "e2e", "device", "all"]); t.set_defaults(fn=cmd_test)
    si = sub.add_parser("sim"); si.add_argument("sim_args", nargs=argparse.REMAINDER); si.set_defaults(fn=cmd_sim)
    sc = sub.add_parser("screen"); sc.add_argument("--host"); sc.add_argument("--scale", type=int, default=10)
    sc.add_argument("--serial", action="store_true", help="force USB serial instead of HTTP"); sc.set_defaults(fn=cmd_screen)
    pn = sub.add_parser("png"); pn.add_argument("ppm", nargs="+"); pn.add_argument("--scale", type=int, default=10)
    pn.set_defaults(fn=cmd_png)
    hk = sub.add_parser("hooks", help="print a Claude Code hooks block for a Tidbyt URL")
    hk.add_argument("--url", default="http://127.0.0.1:8064"); hk.add_argument("--host")
    hk.add_argument("--token", action="store_true", help="send X-Tidbyt-Token from $TIDBYT_TOKEN")
    hk.set_defaults(fn=cmd_hooks)
    he = sub.add_parser("health"); he.add_argument("--host"); he.add_argument("--serial", action="store_true")
    he.set_defaults(fn=cmd_health)
    a = p.parse_args()
    log.info("tb %s", " ".join(sys.argv[1:]))
    a.fn(a)


if __name__ == "__main__":
    main()
