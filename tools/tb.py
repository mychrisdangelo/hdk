#!/usr/bin/env python3
"""tb — the one dev CLI for the Claude Tidbyt project.

Every Claude Code skill in .claude/skills/ shells out to this file so there is
exactly one code path for building, flashing, monitoring and finding the
device. Everything it does is logged to stderr and to logs/tb.log.

Usage:
  python3 tools/tb.py doctor
  python3 tools/tb.py build   [--env tidbyt]
  python3 tools/tb.py flash   [--env tidbyt]
  python3 tools/tb.py monitor [--seconds 15] [--no-reset] [--grep PATTERN]
  python3 tools/tb.py ip      [--seconds 20]
  python3 tools/tb.py backup
  python3 tools/tb.py restore --image backups/<file>.bin --yes
  python3 tools/tb.py test    [unit|integration|device|all]
  python3 tools/tb.py sim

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
    with serial.Serial(port, 115200, timeout=0.2) as s:
        if reset:
            log.info("rebooting device via RTS (DTR low keeps it out of the bootloader)")
            s.dtr = False
            s.rts = True
            time.sleep(0.1)
            s.rts = False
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


def cmd_build(a: argparse.Namespace) -> None:
    env = load_dotenv()
    for k in ["TIDBYT_WIFI_SSID", "TIDBYT_WIFI_PASSWORD", "TIDBYT_REMOTE_URL"]:
        env.setdefault(k, "")
    run(["pio", "run", "-e", a.env], env=env)
    elf = ROOT / ".pio" / "build" / a.env / "firmware.bin"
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
    run(["pio", "run", "-e", a.env, "-t", "upload", "--upload-port", port], env=env)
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
    if a.suite in ("device", "all") and a.suite == "device":
        results["device"] = "pass" if run(["pio", "test", "-e", DEFAULT_ENV, "--upload-port", find_port()], check=False) == 0 else "FAIL"
    for k, v in results.items():
        log.info("test %-12s %s", k, v)
    sys.exit(1 if "FAIL" in results.values() else 0)


def cmd_sim(_: argparse.Namespace) -> None:
    sim = ROOT / ".pio" / "build" / "sim" / "program"
    if "[env:sim]" not in (ROOT / "platformio.ini").read_text():
        log.error("simulator not built yet (Phase 1 deliverable: [env:sim] in platformio.ini)")
        sys.exit(2)
    run(["pio", "run", "-e", "sim"])
    os.execv(str(sim), [str(sim)])


def main() -> None:
    setup_logging()
    p = argparse.ArgumentParser(prog="tb", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("doctor").set_defaults(fn=cmd_doctor)
    b = sub.add_parser("build"); b.add_argument("--env", default=DEFAULT_ENV); b.set_defaults(fn=cmd_build)
    f = sub.add_parser("flash"); f.add_argument("--env", default=DEFAULT_ENV)
    f.add_argument("--no-backup-check", action="store_true"); f.set_defaults(fn=cmd_flash)
    m = sub.add_parser("monitor"); m.add_argument("--seconds", type=float, default=15)
    m.add_argument("--no-reset", action="store_true"); m.add_argument("--grep"); m.set_defaults(fn=cmd_monitor)
    i = sub.add_parser("ip"); i.add_argument("--seconds", type=float, default=20); i.set_defaults(fn=cmd_ip)
    sub.add_parser("backup").set_defaults(fn=cmd_backup)
    r = sub.add_parser("restore"); r.add_argument("--image", required=True)
    r.add_argument("--yes", action="store_true"); r.set_defaults(fn=cmd_restore)
    t = sub.add_parser("test"); t.add_argument("suite", nargs="?", default="all",
                                               choices=["unit", "integration", "device", "all"]); t.set_defaults(fn=cmd_test)
    sub.add_parser("sim").set_defaults(fn=cmd_sim)
    a = p.parse_args()
    log.info("tb %s", " ".join(sys.argv[1:]))
    a.fn(a)


if __name__ == "__main__":
    main()
