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
  python3 tools/tb.py stack   [--top 5] [--budget B] [--host]       # worst static shell-task stack path
  python3 tools/tb.py smoke   --url U [--seconds 60]                # post-flash soak: no reboot, floors, frames
  python3 tools/tb.py sim
  python3 tools/tb.py screen  [--host IP | --serial] [--scale 10]  # live 64x32 frame -> logs/screen-*.png
  python3 tools/tb.py health  [--host IP | --serial]
  python3 tools/tb.py png     test/golden/*.ppm          # view golden frames as PNG
  python3 tools/tb.py hooks   [--url U] [--host NAME] [--token]   # Claude Code hooks block
  python3 tools/tb.py connect [--url http://claude-tidbyt.local] [--scope local|project|user] [--yes]

Config: copy .env.example to .env (gitignored) for WiFi credentials etc.
Override the serial port with TIDBYT_PORT=/dev/cu.xxx.
"""
from __future__ import annotations

import argparse
import urllib.request
import json
import contextlib
import hashlib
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

TETHER_BAUD = 921600  # the Tidbyt's console / USB tether (sdkconfig CONFIG_ESP_CONSOLE_UART_BAUDRATE)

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


TOKEN_FILE = ROOT / ".device-token"


def device_token(create: bool = False) -> str | None:
    """The API token Claude Code sends over WiFi (X-Tidbyt-Token). $TIDBYT_TOKEN / .env wins; otherwise a random
    token kept in .device-token (gitignored, mode 600), created on first build/flash. Never logged."""
    env_tok = load_dotenv().get("TIDBYT_TOKEN", "") if (ROOT / ".env").exists() else os.environ.get("TIDBYT_TOKEN", "")
    if env_tok:
        return env_tok
    if TOKEN_FILE.exists():
        return TOKEN_FILE.read_text().strip() or None
    if not create:
        return None
    import secrets
    TOKEN_FILE.write_text(secrets.token_hex(16) + "\n")
    TOKEN_FILE.chmod(0o600)
    log.info("generated a device API token -> %s (not printed; tb.py connect writes it into the hooks)", TOKEN_FILE.name)
    return TOKEN_FILE.read_text().strip()


def firmware_env() -> dict[str, str]:
    """Environment for pio: WiFi creds from .env plus the API token, for extra_scripts/pre.py to bake in."""
    env = load_dotenv()
    for k in ["TIDBYT_WIFI_SSID", "TIDBYT_WIFI_PASSWORD", "TIDBYT_REMOTE_URL"]:
        env.setdefault(k, "")
    env["TIDBYT_TOKEN"] = device_token(create=True) or ""
    log.info("firmware settings: wifi ssid %s, password %s, api token %s (values not logged)",
             "set" if env["TIDBYT_WIFI_SSID"] else "EMPTY (WiFi off)", "set" if env["TIDBYT_WIFI_PASSWORD"] else "empty",
             "set" if env["TIDBYT_TOKEN"] else "empty")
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
    s.port, s.baudrate, s.timeout = port, TETHER_BAUD, timeout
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
    try:
        s = open_serial(port)
    except Exception as e:  # noqa: BLE001
        if bridge_up():
            log.error("%s is held by the USB bridge — device logs are in logs/device.log (tail -f logs/device.log)", port)
        else:
            log.error("cannot open %s: %s", port, e)
        sys.exit(1)
    with s:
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
    env = firmware_env()
    proj = project_args(a)
    run(["pio", "run", "-e", a.env] + proj, env=env)
    elf = (ROOT / a.project if a.project else ROOT) / ".pio" / "build" / a.env / "firmware.bin"
    if elf.exists():
        log.info("firmware: %s (%d KiB)", elf.relative_to(ROOT), elf.stat().st_size // 1024)
    log.info("build OK (env=%s)", a.env)
    if a.env == DEFAULT_ENV and not a.project:  # static shell-stack estimate: a warning unless --strict
        ok = stack_check(a.env, top=3, full=False, strict=a.strict)
        if not ok and a.strict:
            log.error("build --strict: shell stack estimate over budget (python3 tools/tb.py stack for the paths)")
            sys.exit(1)
        if not size_check(a.env):  # memory budgets: over budget fails the build
            sys.exit(1)


def size_check(env: str) -> bool:
    """IRAM / internal DRAM / app-slot budgets from the device ELF (tools/sizecheck.py). Logs every line, the delta
    since the last build, warnings and failures. Returns False only when a budget is exceeded."""
    sys.path.insert(0, str(ROOT / "tools"))
    try:
        import sizecheck
        r = sizecheck.analyse(ROOT, env)
    except Exception as e:  # noqa: BLE001 — a broken analysis must never break a build
        log.warning("size check could not run: %s", e)
        return True
    for line in r.lines:
        log.info("size: %s", line)
    for w in r.warnings:
        log.warning("size: %s", w)
    for f in r.failures:
        log.error("size: OVER BUDGET: %s", f)
    log.info("size check %s (budgets in tools/sizecheck.py)", "OK" if r.ok else "FAILED")
    return r.ok


def cmd_size(a: argparse.Namespace) -> None:
    """Memory budgets of the last device build (IRAM, internal DRAM, PSRAM, app slot)."""
    if not (ROOT / ".pio" / "build" / a.env / "firmware.elf").exists():
        log.error("no build for %s yet: python3 tools/tb.py build", a.env)
        sys.exit(1)
    sys.exit(0 if size_check(a.env) else 1)


def stack_check(env: str, top: int = 5, full: bool = True, strict: bool = False, budget: int | None = None,
                margin: int = 1024, allowance: int = 0) -> bool:
    """Worst static shell-task stack path from the device ELF + GCC call graphs (tools/stackcheck.py). Logs the
    report (also logs/stack-report.txt); returns False when the estimate is over budget. Never raises."""
    sys.path.insert(0, str(ROOT / "tools"))
    try:
        import stackcheck as sc
        t0 = time.time()
        an = sc.analyse(ROOT, env, budget=budget, margin=margin, indirect_allowance=allowance)
    except Exception as e:  # noqa: BLE001 — a broken analysis must never break a build
        (log.error if strict else log.warning)("stack check could not run: %s", e)
        return not strict
    lines = sc.format_report(an, top=top, full=full)
    LOG_DIR.mkdir(exist_ok=True)
    (LOG_DIR / "stack-report.txt").write_text("\n".join(sc.format_report(an, top=10, full=True)) + "\n")
    for line in lines:
        (log.info if an.ok else log.warning)("stack: %s", line)
    log.info("stack check %s in %.1fs (estimate %d of %d B, budget %d; full report logs/stack-report.txt)",
             "OK" if an.ok else "OVER BUDGET", time.time() - t0, an.estimate, an.stack, an.budget)
    return an.ok


def cmd_stack(a: argparse.Namespace) -> None:
    """Static worst-case stack of the shell task (the core's task) from the last device build."""
    elf = ROOT / ".pio" / "build" / a.env / "firmware.elf"
    if a.build or not elf.exists():
        log.info("building %s first (the analysis reads its ELF and .ci call graphs)", a.env)
        run(["pio", "run", "-e", a.env], env=firmware_env())
    ok = stack_check(a.env, top=a.top, full=True, strict=True, budget=a.budget, margin=a.margin, allowance=a.indirect_allowance)
    if a.host:
        stack_host_calibration()
    sys.exit(0 if ok else 1)


def cmd_smoke(a: argparse.Namespace) -> None:
    """Post-flash soak (tools/smoke.py) against a device, the USB bridge or the simulator."""
    sys.path.insert(0, str(ROOT / "tools"))
    import smoke
    slog = logging.getLogger("smoke")
    slog.handlers, slog.propagate = log.handlers, False
    slog.setLevel(logging.INFO)
    token = a.token or device_token()
    log.info("smoke against %s for %.0fs (token %s)", a.url, a.seconds, "set" if token else "none")
    r = smoke.run(a, token)
    log.info("smoke %s", "PASS" if r.ok else "FAIL: " + "; ".join(r.reasons))
    sys.exit(0 if r.ok else 1)


def stack_host_calibration() -> None:
    """Host (clang, sim build) vs device (GCC xtensa) frames for the same core functions: why the sim's measured
    high-water and the device's differ."""
    import glob
    sys.path.insert(0, str(ROOT / "tools"))
    import stackcheck as sc
    run(["pio", "run", "-e", "sim"])
    host = sc.parse_su(glob.glob(str(ROOT / ".pio/build/sim/src/core/**/*.su"), recursive=True))
    dev: dict[str, int] = {}
    for d in sc.parse_ci(glob.glob(str(ROOT / ".pio/build" / DEFAULT_ENV / "src/core/**/*.ci"), recursive=True)).values():
        dev[d["name"]] = max(dev.get(d["name"], 0), d["frame"])
    common = sorted(set(host) & set(dev))
    if not common:
        log.warning("calibration: no common functions (build both: tb.py build && pio run -e sim)")
        return
    hs, ds = sum(host[f][0] for f in common), sum(dev[f] for f in common)
    log.info("calibration: %d core functions: host frames %d B vs xtensa %d B (x%.2f)", len(common), hs, ds, hs / ds)
    for f in sorted(common, key=lambda f: -(host[f][0] - dev[f]))[:8]:
        log.info("calibration:   %-28s host %5d  xtensa %5d", f, host[f][0], dev[f])


def cmd_flash(a: argparse.Namespace) -> None:
    if not list(BACKUP_DIR.glob("*.bin")) and not a.no_backup_check:
        log.error("no stock backup in backups/ — run `tb.py backup` first (or pass --no-backup-check)")
        sys.exit(2)
    env = firmware_env()
    if not env.get("TIDBYT_WIFI_SSID"):
        log.warning("TIDBYT_WIFI_SSID unset — device will boot without WiFi (cp .env.example .env and fill both WiFi keys)")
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


def chip_mac(port: str) -> str:
    """Read the ESP32's MAC (names the backup so units never mix up)."""
    out = subprocess.run(["esptool.py", "--port", port, "read_mac"], cwd=ROOT, capture_output=True, text=True).stdout
    m = re.search(r"MAC: ([0-9a-f:]{17})", out)
    return m.group(1).replace(":", "") if m else "unknown"


def cmd_backup(a: argparse.Namespace) -> None:
    """Full 8MB flash backup, read in verified chunks so a flaky USB link only costs one chunk.

    Chunks are kept in backups/.partial-<mac>/ between runs: re-running resumes. esptool checks each
    chunk's MD5 against the chip, so a chunk on disk is a good chunk."""
    BACKUP_DIR.mkdir(exist_ok=True)
    port = find_port()
    mac = chip_mac(port)
    log.info("backing up unit %s on %s (chunk %dKB, baud %d)", mac, port, a.chunk // 1024, a.baud)
    part_dir = BACKUP_DIR / f".partial-{mac}"
    part_dir.mkdir(exist_ok=True)
    total, n_chunks = 0x800000, 0x800000 // a.chunk
    t0 = time.time()
    for i in range(n_chunks):
        f = part_dir / f"{i:03d}.bin"
        if f.exists() and f.stat().st_size == a.chunk:
            continue
        for attempt in range(1, a.retries + 1):
            baud = a.baud if attempt < 3 else 115200  # slow down after repeated failures
            port = find_port()  # the USB device may have re-enumerated
            tmp = f.with_suffix(".tmp")
            # --after no_reset: stay in the ROM loader between chunks. A hard reset per chunk boots the app dozens of
            # times in a row, which the back button's restart counting would read as quick presses.
            rc = subprocess.call(["esptool.py", "--port", port, "--baud", str(baud), "--after", "no_reset", "read_flash",
                                  hex(i * a.chunk), hex(a.chunk), str(tmp)], cwd=ROOT,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            if rc == 0 and tmp.exists() and tmp.stat().st_size == a.chunk:
                tmp.rename(f)
                done = sum(1 for x in part_dir.glob("*.bin"))
                log.info("chunk %d/%d ok (0x%06x, baud %d, try %d) — %d%% after %.0fs", i + 1, n_chunks,
                         i * a.chunk, baud, attempt, done * 100 // n_chunks, time.time() - t0)
                break
            tmp.unlink(missing_ok=True)
            log.warning("chunk %d/%d failed (rc %d, try %d/%d); retrying in 2s", i + 1, n_chunks, rc, attempt, a.retries)
            time.sleep(2)
        else:
            log.error("chunk %d failed %d times; progress kept in %s — re-run to resume", i + 1, a.retries, part_dir)
            sys.exit(1)
    out = BACKUP_DIR / f"{a.name or 'flash'}-{mac}-{dt.datetime.now():%Y%m%d-%H%M%S}.bin"
    with open(out, "wb") as w:
        for i in range(n_chunks):
            w.write((part_dir / f"{i:03d}.bin").read_bytes())
    data = out.read_bytes()
    if len(data) != total or data.count(0xFF) == total:
        log.error("backup looks wrong (size %d, blank=%s); keeping chunks in %s", len(data), data.count(0xFF) == total, part_dir)
        sys.exit(1)
    for x in part_dir.iterdir():
        x.unlink()
    part_dir.rmdir()
    log.info("backup written: %s (%d bytes, sha256 %s). Contains device WiFi creds/keys — never commit.",
             out, len(data), hashlib.sha256(data).hexdigest()[:16])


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
        os.environ["CLAUDE_E2E"] = "1"  # the e2e tests are opt-in (they spend tokens); asking for them is the opt-in
        log.info("e2e: real Claude Code sessions (interactive ones in a pseudo-terminal); evidence in logs/e2e/")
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

BRIDGE = "127.0.0.1:8064"


def bridge_up() -> bool:
    """Is tools/bridge.py (or the simulator) serving on localhost:8064?"""
    import urllib.request
    try:
        urllib.request.urlopen(f"http://{BRIDGE}/api/v1/health", timeout=1.5).read()
        return True
    except OSError:
        return False


def try_host(host: str | None) -> str | None:
    """Explicit --host, else the USB bridge on localhost, else mDNS; None if nothing answers over HTTP."""
    if host:
        return host
    if bridge_up():
        log.info("using the bridge/sim at %s", BRIDGE)
        return BRIDGE
    try:
        ip = socket.gethostbyname(MDNS_HOST)
        log.info("mDNS %s -> %s", MDNS_HOST, ip)
        return ip
    except OSError:
        log.info("mDNS %s not resolvable", MDNS_HOST)
        return None


def http_get(url: str, timeout: float = 5) -> bytes:
    """GET with the device token (if we know one): needed for anything but a minimal health over WiFi."""
    req = urllib.request.Request(url)
    tok = device_token()
    if tok:
        req.add_header("X-Tidbyt-Token", tok)
    return urllib.request.urlopen(req, timeout=timeout).read()


def tether_request(method: str, path: str, timeout: float = 15, body: bytes = b"") -> tuple[int, str, bytes]:
    """One HTTP API request straight over the USB tether (when no bridge holds the port)."""
    sys.path.insert(0, str(ROOT / "tools"))
    import tether
    port = find_port()
    try:
        ser = tether.open_port(port)
    except Exception as e:  # noqa: BLE001
        log.error("cannot open %s (%s). If the bridge is running, use it: it owns the port.", port, e)
        sys.exit(1)
    link = tether.Link(ser)
    try:
        t0 = time.time()
        status, ctype, out = link.request(method, path, body, timeout=timeout)
        log.info("tether %s %s -> %d %s (%d bytes) in %.0fms", method, path, status, ctype, len(out), (time.time() - t0) * 1000)
        return status, ctype, out
    except (TimeoutError, IOError) as e:
        log.error("tether request failed: %s (is the Claude Tidbyt firmware flashed? `tb.py monitor` to check)", e)
        sys.exit(1)
    finally:
        link.close()


def write_png(path: Path, w: int, h: int, rgb: bytes) -> None:
    """Minimal PNG writer (no Pillow dependency)."""
    import struct, zlib
    raw = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t: bytes, d: bytes) -> bytes:
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def grab_frame(a: argparse.Namespace) -> tuple[int, int, bytes, str]:
    import base64, urllib.request
    host = None if a.serial else try_host(a.host)
    if host:
        url = f"http://{host}/api/v1/screen.ppm"
        t0 = time.time()
        try:
            data = http_get(url, timeout=10)
            log.info("GET %s -> %d bytes in %.0fms", url, len(data), (time.time() - t0) * 1000)
            parts = data.split(b"\n", 3)
            w, h = map(int, parts[1].split())
            return w, h, parts[3], "http"
        except OSError as e:
            log.warning("HTTP screen grab failed (%s); falling back to serial", e)
    status, _, data = tether_request("GET", "/api/v1/screen.ppm")
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3], "usb-tether"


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


def cmd_display(a: argparse.Namespace) -> None:
    """This unit's LED colour order over USB: some Gen1 panels have green and blue swapped (orange looks purple)."""
    import json
    if a.order is None:
        st, _, out = tether_request("GET", "/api/v1/display")
    else:
        st, _, out = tether_request("POST", "/api/v1/display", body=json.dumps({"order": a.order}).encode())
    print(out.decode(errors="replace"))
    if st != 200:
        sys.exit(1)


def cmd_health(a: argparse.Namespace) -> None:
    import json, urllib.request
    host = None if a.serial else try_host(a.host)
    if host:
        try:
            body = http_get(f"http://{host}/api/v1/health").decode()
            log.info("health via http %s", host)
            print(json.dumps(json.loads(body), indent=2))
            return
        except OSError as e:
            log.warning("HTTP health failed (%s); falling back to serial", e)
    status, _, body = tether_request("GET", "/api/v1/health")
    log.info("health via usb tether")
    print(json.dumps(json.loads(body), indent=2))


def cmd_bridge(a: argparse.Namespace) -> None:
    """Run tools/bridge.py in the foreground (extra args pass through)."""
    args = [sys.executable, str(ROOT / "tools" / "bridge.py")] + a.bridge_args
    log.info("exec %s", " ".join(args))
    os.execv(sys.executable, args)



# ---------------------------------------------------------------- sharing the serial port with a dev bridge

def bridge_pids() -> list[int]:
    r = subprocess.run(["pgrep", "-f", "tools/bridge.py"], capture_output=True, text=True)
    return [int(x) for x in r.stdout.split() if int(x) != os.getpid()]


@contextlib.contextmanager
def port_free():
    """Port commands (flash, monitor, backup, restore, ip) need the serial port. A dev bridge holding it is
    stopped first and NOT restarted: nothing of ours keeps running on the Mac behind the user's back."""
    pids = bridge_pids()
    if pids:
        log.info("stopping the USB dev bridge (pids %s) to free the serial port; restart it with `tb.py bridge` if needed", pids)
        subprocess.run(["pkill", "-f", "tools/bridge.py"])
        end = time.time() + 5
        while bridge_pids() and time.time() < end:
            time.sleep(0.1)
        if bridge_pids():
            log.error("bridge still running after 5s: %s", bridge_pids())
            sys.exit(1)
    yield


PORT_COMMANDS = {"flash", "monitor", "ip", "backup", "restore"}

STATUS_EVENTS = ["SessionStart", "UserPromptSubmit", "Notification", "SubagentStart", "SubagentStop", "StopFailure"]
TOOL_STATUS_EVENTS = ["PreToolUse", "PostToolUse", "PostToolUseFailure", "PermissionDenied"]
# Status hooks give up connecting after 1 s (an unreachable Tidbyt costs <= 1 s per hook, not 5); decide hooks
# after 3 s (then -m holds the answer up to 300 s). --connect-timeout includes the .local name lookup.
STATUS_CONNECT_TIMEOUT, DECIDE_CONNECT_TIMEOUT = 1, 3
# https://: the connect phase includes a full TLS handshake on the ESP32 (every hook is a new curl). Same as connect.py.
TLS_STATUS_CONNECT_TIMEOUT, TLS_DECIDE_CONNECT_TIMEOUT = 2, 4
DECIDE_STATUS_MESSAGE = "Waiting on the Tidbyt…"  # Claude Code's spinner text while a decide hook is held
# DONE · NEXT?: a second Stop hook, asyncRewake (runs in the background, Claude finishes at once). curl long-polls
# /hooks/next; a reply picked on the Tidbyt comes back as text → printed to stderr + exit 2 → Claude wakes with it.
# Empty answer / Tidbyt unreachable → exit 0, silent. The device answers first (APP_POLL_TIMEOUT_MS 3500 s).
NEXT_TIMEOUT = 3600
# SessionStart / UserPromptSubmit also tell the Tidbyt the git branch and Claude Code's own AI title for the session,
# so it can show REPO:BRANCH and the title without running a model. Plain sh, nothing installed:
#   branch: walk up from $CLAUDE_PROJECT_DIR to the .git (a worktree's .git file → its gitdir), read HEAD's
#           refs/heads/… — no git binary (so never macOS's "install developer tools" popup), "" when detached / none;
#   title:  the latest "aiTitle" in the last 256 KB of the session transcript (transcript_path from the hook JSON;
#           Claude Code writes these "ai-title" lines itself; an undocumented format, so "" when it isn't there).
# Both are reduced to a safe character set, then spliced in as the first JSON members ("tidbyt_branch",
# "tidbyt_title"); a body that doesn't start with "{" passes through untouched. Anything failing → "" and the hook
# still posts. The device keeps the last non-empty value.
ENRICH_EVENTS = ("SessionStart", "UserPromptSubmit")
ENRICH_SH = (
    "j=$(cat); d=${CLAUDE_PROJECT_DIR:-$PWD}; "
    "while [ \"$d\" != / ] && [ ! -e \"$d/.git\" ]; do d=$(dirname \"$d\"); done; "
    "g=$d/.git; [ -f \"$g\" ] && g=$(sed -n 's/^gitdir: *//p' \"$g\") && case $g in /*) ;; *) g=$d/$g;; esac; "
    "b=$(sed -n 's|^ref: refs/heads/||p' \"$g/HEAD\" 2>/dev/null | tr -cd 'A-Za-z0-9._/+-' | cut -c1-31); "
    "t=$(printf '%s' \"$j\" | sed -n 's/.*\"transcript_path\" *: *\"\\([^\"]*\\)\".*/\\1/p' | head -n 1); "
    "a=$([ -f \"$t\" ] && tail -c 262144 \"$t\" | grep -o '\"aiTitle\":\"[^\"]*\"' | tail -n 1 | cut -d '\"' -f 4 "
    "| tr -cd 'A-Za-z0-9 ._,:()/+-' | tr -s ' ' | cut -c1-63); "
    "printf '%s' \"$j\" | sed \"1s|^{|{\\\"tidbyt_branch\\\":\\\"$b\\\",\\\"tidbyt_title\\\":\\\"$a\\\",|\" | "
)
# PreToolUse also sends what Claude last SAID (the "⏺ Merging the branch…" narration between tool calls): no hook
# carries it, but Claude Code has already written it to the session transcript as its own line before the tool call.
# The latest assistant text block in the last 256 KB (not a subagent's), JSON escapes undone (\n → space, \" → '),
# first 300 bytes, & and | escaped for sed; spliced in as "tidbyt_say". The Tidbyt's READ view (△) shows it big.
# Plain sh + grep/sed/tr (no python, no git); ~15 ms; nothing there → "" and the hook still posts.
SAY_EVENTS = ("PreToolUse",)
SAY_SH = (
    r"""j=$(cat); t=$(printf '%s' "$j" | sed -n 's/.*"transcript_path" *: *"\([^"]*\)".*/\1/p' | head -n 1); """
    r"""m=$([ -f "$t" ] && tail -c 262144 "$t" | grep '"role":"assistant"' | grep -v '"isSidechain":true' """
    r"""| grep -E -o '"type":"text","text":"([^"\\]|\\.)*"' | tail -n 1 | cut -c23- """
    r"""| sed -e 's/"$//' -e 's/\\\\/\//g' -e 's/\\[nrtbf]/ /g' -e 's/\\u[0-9a-fA-F]\{4\}//g' -e 's/\\"/"/g' """
    r"""| tr -d '\134' | tr '\042' '\047' | tr -s ' ' | cut -c1-300 | sed -e 's/[&|]/\\&/g'); """
    r"""printf '%s' "$j" | sed "1s|^{|{\"tidbyt_say\":\"$m\",|" | """
)


_CONNECT_PY = None


def connect_py():
    """web/connect.py as a module: the pinned-HTTPS helpers (spki_pin, pinned_request, pair_pinned, pair_code) live
    there once — the Tidbyt serves that file to computers without the repo, and tb.py uses the same code."""
    global _CONNECT_PY
    if _CONNECT_PY is None:
        import importlib.util
        spec = importlib.util.spec_from_file_location("tidbyt_connect", ROOT / "web" / "connect.py")
        _CONNECT_PY = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(_CONNECT_PY)
    return _CONNECT_PY


def hooks_config(base: str, host: str, token: "bool | str", decide_timeout: int = 300, pin: str | None = None) -> dict:
    """Claude Code `hooks` block pointing at a Tidbyt (device, sim or USB bridge).

    /hooks          status events, always answered immediately with {}
    /hooks/decide   PermissionRequest + PreToolUse(AskUserQuestion): held until a button press.
    /hooks/next     Stop, from an asyncRewake hook: Claude finishes at once; the poll waits (up to an hour) for a
                    DONE · NEXT? reply on the Tidbyt (keep going / run the tests / commit it / …), which wakes
                    Claude through exit 2. Typing in the terminal releases it.
    """
    base = base.rstrip("/")
    import shlex
    tls = connect_py().curl_tls_args(base, pin)  # https://: -k --pinnedpubkey sha256//<pin> (the key, not a CA)

    # Command hooks running the Mac's own curl (nothing installed): Claude Code's stdin is the hook JSON, curl's
    # stdout is the answer. Tidbyt off / bridge down / HTTP error → curl prints nothing, `|| true` exits 0, and
    # Claude Code carries on silently instead of printing "hook failed: ECONNREFUSED" on every step.
    def h(path: str, timeout: int) -> dict:
        decide = path.endswith("/decide")
        hdr = ["-H", "Content-Type: application/json", "-H", f"X-Tidbyt-Host: {host}"]
        if isinstance(token, str) and token:  # WiFi: the device token itself (per-machine once pairing lands)
            tok = "-H " + shlex.quote(f"X-Tidbyt-Token: {token}")
        elif token:
            tok = '-H "X-Tidbyt-Token: $TIDBYT_TOKEN"'
        else:
            tok = ""
        if tls:
            ct = TLS_DECIDE_CONNECT_TIMEOUT if decide else TLS_STATUS_CONNECT_TIMEOUT
        else:
            ct = DECIDE_CONNECT_TIMEOUT if decide else STATUS_CONNECT_TIMEOUT
        cmd = (f"curl -sf {tls}--connect-timeout {ct} -m {timeout} -X POST {' '.join(shlex.quote(x) for x in hdr)} {tok} "
               f"--data-binary @- {shlex.quote(base + path)} || true").replace("  ", " ")
        hook = {"type": "command", "command": cmd, "timeout": timeout + 2}
        if decide:  # the person at the terminal sees why Claude paused
            hook["statusMessage"] = DECIDE_STATUS_MESSAGE
        return hook

    def next_hook() -> dict:
        curl = h("/hooks/next", NEXT_TIMEOUT)["command"][: -len(" || true")]
        cmd = f'r=$({curl}) && [ -n "$r" ] && [ "$r" != "{{}}" ] && {{ printf \'%s\\n\' "$r" >&2; exit 2; }}; exit 0'
        return {"type": "command", "command": cmd, "timeout": NEXT_TIMEOUT + 10, "asyncRewake": True}

    hooks: dict = {ev: [{"hooks": [h("/hooks", 5)]}] for ev in STATUS_EVENTS}
    for ev in ENRICH_EVENTS:  # + branch and AI title (see ENRICH_SH)
        hooks[ev][0]["hooks"][0]["command"] = ENRICH_SH + hooks[ev][0]["hooks"][0]["command"]
    for ev in TOOL_STATUS_EVENTS:
        hooks[ev] = [{"matcher": "*", "hooks": [h("/hooks", 5)]}]
    for ev in SAY_EVENTS:  # + what Claude last said (see SAY_SH)
        hooks[ev][0]["hooks"][0]["command"] = SAY_SH + hooks[ev][0]["hooks"][0]["command"]
    hooks["PreToolUse"].append({"matcher": "AskUserQuestion", "hooks": [h("/hooks/decide", decide_timeout)]})
    hooks["PermissionRequest"] = [{"matcher": "*", "hooks": [h("/hooks/decide", decide_timeout)]}]
    hooks["Stop"] = [{"hooks": [h("/hooks", 5), next_hook()]}]
    hooks["SessionEnd"] = [{"hooks": [h("/hooks", 2)]}]
    return {"hooks": hooks}


def _settings_path(scope: str, directory: str | None) -> Path:
    if scope == "user":
        return Path.home() / ".claude" / "settings.json"
    base = Path(directory or os.getcwd()).resolve()
    return base / ".claude" / ("settings.local.json" if scope == "local" else "settings.json")


def _is_tidbyt_hook(h: dict) -> bool:
    """Ours: curl command hooks carrying X-Tidbyt-Host, or the older http hooks with that header."""
    return isinstance(h, dict) and ("X-Tidbyt-Host" in (h.get("headers") or {}) or "X-Tidbyt-Host:" in h.get("command", ""))


def hook_pin(h: dict) -> "str | None":
    """The key pin a Tidbyt hook carries (curl --pinnedpubkey sha256//…), or None (plain HTTP / USB)."""
    import re
    m = re.search(r"--pinnedpubkey sha256//([A-Za-z0-9+/=]{44})", h.get("command", "") if isinstance(h, dict) else "")
    return m.group(1) if m else None


def hook_target(h: dict) -> "tuple[str, str] | None":
    """(base URL, token or '') of a Tidbyt /hooks/decide hook, either format."""
    import re
    if h.get("url", "").endswith("/hooks/decide"):
        return h["url"][: -len("/hooks/decide")], (h.get("headers") or {}).get("X-Tidbyt-Token", "")
    m = re.search(r"'?(https?://[^' ]+)/hooks/decide", h.get("command", ""))
    if not m:
        return None
    t = re.search(r"X-Tidbyt-Token: ([^'\"]+)", h["command"])
    return m.group(1), (t.group(1) if t else "")


def _strip_tidbyt(cfg: dict) -> int:
    """Remove every Tidbyt hook (identified by its X-Tidbyt-Host header); returns how many were removed."""
    removed = 0
    hooks = cfg.get("hooks") or {}
    for ev in list(hooks):
        groups = []
        for g in hooks[ev]:
            keep = [h for h in g.get("hooks", []) if not _is_tidbyt_hook(h)]
            removed += len(g.get("hooks", [])) - len(keep)
            if keep:
                groups.append({**g, "hooks": keep})
        if groups:
            hooks[ev] = groups
        else:
            del hooks[ev]
    if "hooks" in cfg and not cfg["hooks"]:
        del cfg["hooks"]
    return removed


def _apply_settings(path: Path, new: dict, yes: bool, what: str, redact: str | None = None) -> None:
    import difflib, json, shutil
    old_text = path.read_text() if path.exists() else ""
    new_text = json.dumps(new, indent=2) + "\n" if new else ""
    if old_text == new_text:
        log.info("%s: already %s — nothing to change", path, what)
        print(f"{path}: no change")
        return
    diff = "".join(difflib.unified_diff(old_text.splitlines(True), new_text.splitlines(True), str(path), str(path) + " (new)"))
    if redact:  # the diff is shown to the user / in transcripts: never the token itself
        diff = diff.replace(redact, "<device token>")
    print(diff or "(file will be removed)")
    if not yes:
        print(f"\nNot written. Re-run with --yes to apply ({what}).")
        log.info("dry run for %s (%s)", path, what)
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists():
        bak = path.with_name(path.name + ".bak-tidbyt")
        shutil.copy2(path, bak)
        log.info("backup -> %s", bak)
    if new_text:
        path.write_text(new_text)
    else:
        path.unlink()
    log.info("%s: %s", path, what)
    print(f"\n{what}: {path}\nRunning sessions: type /hooks to reload. New sessions pick it up automatically.")


def _is_local(url: str) -> bool:
    from urllib.parse import urlparse
    return urlparse(url).hostname in ("127.0.0.1", "localhost", "::1")


def token_works(url: str, token: str, pin: str | None = None) -> bool:
    """Does the Tidbyt at `url` accept this token? (Never logs the token.) https:// only with the pin: the token is
    sent only over a connection whose key matches it."""
    try:
        if url.startswith("https://"):
            if not pin:
                return False
            st, data, _ = connect_py().pinned_request(url.rstrip("/") + "/api/v1/health", pin,
                                                      headers={"X-Tidbyt-Token": token}, timeout=5)
            return st == 200 and bool(json.loads(data).get("authed"))
        req = urllib.request.Request(url.rstrip("/") + "/api/v1/health", headers={"X-Tidbyt-Token": token})
        return bool(json.loads(urllib.request.urlopen(req, timeout=5).read()).get("authed"))
    except (OSError, ValueError):
        return False


def known_pins() -> "dict[str, str]":
    """{base URL: key pin} from the Tidbyt hooks already in this Mac's Claude Code settings."""
    out: dict[str, str] = {}
    for f in [Path.home() / ".claude" / "settings.json", _settings_path("local", None), _settings_path("project", None)]:
        try:
            cfg = json.loads(f.read_text())
        except (OSError, ValueError):
            continue
        for gs in (cfg.get("hooks") or {}).values():
            for g in gs:
                for h in g.get("hooks", []):
                    t, p = (hook_target(h), hook_pin(h)) if _is_tidbyt_hook(h) else (None, None)
                    if t and p:
                        out.setdefault(t[0], p)
    return out


def pinned_host(url: str) -> str | None:
    """The key pin this Mac's hooks hold for the Tidbyt at `url`'s host (any scheme/port), or None."""
    from urllib.parse import urlparse
    host = urlparse(url).hostname
    return next((p for u, p in known_pins().items() if urlparse(u).hostname == host), None)


def known_tokens(url: str | None = None, plain_only: bool = False) -> list[str]:
    """Tokens this Mac already has for a Tidbyt: from Tidbyt hooks in Claude Code settings,
    then the developer token (.device-token / $TIDBYT_TOKEN). Order = preference.
    url: only hooks for that host. plain_only: only hooks that already send their token over plain HTTP (a token
    from pinned-HTTPS hooks must never be tried in cleartext: anyone on the WiFi would read it)."""
    from urllib.parse import urlparse
    host = urlparse(url).hostname if url else None
    out: list[str] = []
    files = [Path.home() / ".claude" / "settings.json", _settings_path("local", None), _settings_path("project", None)]
    for f in files:
        try:
            cfg = json.loads(f.read_text())
        except (OSError, ValueError):
            continue
        for gs in (cfg.get("hooks") or {}).values():
            for g in gs:
                for h in g.get("hooks", []):
                    t = hook_target(h) if _is_tidbyt_hook(h) else None
                    if not (t and t[1] and not t[1].startswith("$") and t[1] not in out):
                        continue
                    if host and urlparse(t[0]).hostname != host:
                        continue
                    if plain_only and (t[0].startswith("https://") or hook_pin(h)):
                        continue
                    out.append(t[1])
    dev = device_token()
    if dev and dev not in out:
        out.append(dev)
    return out


def pair(url: str, name: str, timeout: float = 75) -> str:
    """Ask the Tidbyt for this computer's own token: it shows CONNECT <name>? + a code; you press ✕.
    Returns the token (never printed or logged)."""
    base = url.rstrip("/")
    req = urllib.request.Request(base + "/api/v1/pair", data=json.dumps({"name": name}).encode(), method="POST",
                                 headers={"Content-Type": "application/json"})
    try:
        r = json.loads(urllib.request.urlopen(req, timeout=6).read())
    except urllib.error.HTTPError as e:
        die(f"the Tidbyt refused to start pairing: HTTP {e.code} {e.read().decode()[:160]}")
    except OSError as e:
        die(f"couldn't reach the Tidbyt at {base} to pair: {e}")
    code, pid = r["code"], r["pair_id"]
    log.info("pairing as '%s': the Tidbyt shows code %s", name, code)
    print(f"\n  On the Tidbyt: CONNECT {name.upper()}?  CODE {code}\n"
          f"  If the code matches, press ✕ on the controller (○ to refuse). Waiting up to {int(r.get('expires_s', 60))} s…\n",
          flush=True)
    end = time.time() + timeout
    while time.time() < end:
        try:
            st = json.loads(urllib.request.urlopen(f"{base}/api/v1/pair/{pid}", timeout=6).read())
        except urllib.error.HTTPError as e:
            die(f"pairing lost (HTTP {e.code}): start again")
        except OSError as e:
            log.warning("pairing poll failed (%s); retrying", e)
            time.sleep(1)
            continue
        if st.get("state") == "approved":
            log.info("approved on the Tidbyt: this computer has its own token now (not shown)")
            return st["token"]
        if st.get("state") in ("denied", "expired"):
            die(f"pairing {st['state']} on the Tidbyt")
        time.sleep(1)
    die("pairing timed out")
    return ""


def drop_old_mcp(yes: bool) -> None:
    """The Tidbyt no longer has an MCP server: remove a leftover 'tidbyt' entry (user scope) so Claude Code doesn't
    report a failed server at startup."""
    path = Path.home() / ".claude.json"
    try:
        data = json.loads(path.read_text())
    except (OSError, ValueError):
        return
    srv = (data.get("mcpServers") or {}).get("tidbyt")
    if not (isinstance(srv, dict) and srv.get("url", "").endswith("/mcp")):
        return
    print(f"old Tidbyt MCP server in {path}: {'removed' if yes else 'would be removed'} (the Tidbyt has none now)")
    if not yes:
        return
    del data["mcpServers"]["tidbyt"]
    import shutil, tempfile
    shutil.copy2(path, path.with_name(path.name + ".bak-tidbyt"))
    fd, tmp = tempfile.mkstemp(dir=path.parent, prefix=".claude.json.")
    with os.fdopen(fd, "w") as f:
        json.dump(data, f, indent=2)
    os.chmod(tmp, 0o600)
    os.replace(tmp, path)
    log.info("removed the old 'tidbyt' MCP server from %s", path)


CONNECT_HTTPS_WAIT = int(os.environ.get("TIDBYT_HTTPS_WAIT", "30"))  # HTTPS starts ~4-10 s after the Tidbyt boots


def https_upgrade(url: str, public: dict) -> str:
    """The https:// address when the Tidbyt serves HTTPS and pinned pairing (health "https", "pinned_pair")."""
    if not public.get("pinned_pair"):
        return url
    return connect_py().https_base(url.rstrip("/"), public) or url


def discover(url: str, need_token: bool = True) -> dict:
    """Find the Tidbyt at `url` (mDNS .local names resolve natively on macOS) and check it answers.
    Returns the authed health (raises SystemExit with advice on failure); need_token=False: the public one."""
    from urllib.parse import urlparse
    host = urlparse(url).hostname or ""
    try:
        t0 = time.time()
        ip = socket.gethostbyname(host)
        log.info("resolved %s -> %s in %.0fms", host, ip, (time.time() - t0) * 1000)
    except OSError as e:
        log.error("cannot resolve %s (%s). Is the Tidbyt on this WiFi? Try `dns-sd -B _claude-tidbyt._tcp`, "
                  "the IP on the Tidbyt's screen (PS → Home → network row), or `tb.py ip` over USB.", host, e)
        sys.exit(1)
    try:
        if url.startswith("https://"):  # public facts only (nothing sent): the pin is checked before any token goes
            public = json.loads(connect_py().pinned_request(url.rstrip("/") + "/api/v1/health", None, timeout=5)[1])
        else:
            public = json.loads(urllib.request.urlopen(url.rstrip("/") + "/api/v1/health", timeout=5).read())
    except OSError as e:
        log.error("%s resolves to %s but /api/v1/health failed: %s", host, ip, e)
        sys.exit(1)
    if public.get("name") != "claude-tidbyt":
        log.error("%s is not a Claude Tidbyt (health: %s)", url, public)
        sys.exit(1)
    log.info("found Claude Tidbyt %s at %s (api %s)", public.get("version", "?"), ip, public.get("api"))
    if not need_token:
        return public
    try:
        health = json.loads(http_get(url.rstrip("/") + "/api/v1/health"))
    except OSError as e:
        log.error("authed health failed: %s", e)
        sys.exit(1)
    if not health.get("authed"):
        log.error("the Tidbyt does not accept our token (.device-token / $TIDBYT_TOKEN). It was flashed from another "
                  "checkout or token: re-flash with `tb.py flash`, or set TIDBYT_TOKEN.")
        sys.exit(1)
    log.info("token accepted; device wifi=%s ip=%s sessions=%s", health.get("wifi"), health.get("ip"), health.get("sessions"))
    return health


def die(msg: str) -> None:
    log.error(msg)
    sys.exit(1)


def cmd_wifi(a: argparse.Namespace) -> None:
    """Give the Tidbyt your WiFi over the USB cable (trusted); saved in its NVS only if the join works.
    Source, first found: TIDBYT_WIFI_SSID / TIDBYT_WIFI_PASSWORD from your shell, then .env (gitignored);
    otherwise it asks (password typed hidden). The password is never logged or printed."""
    import getpass
    import urllib.request
    base = a.url.rstrip("/")

    def call(method, path, body=None):
        req = urllib.request.Request(base + path, method=method, data=json.dumps(body).encode() if body else None,
                                     headers={"Content-Type": "application/json"})
        with urllib.request.urlopen(req, timeout=10) as r:
            return json.loads(r.read().decode() or "{}")

    try:
        st = call("GET", "/api/v1/wifi")
    except OSError as e:
        die(f"can't reach the Tidbyt at {base} ({e}). Is the USB bridge running (tidbyt-bridge skill)?")
    log.info("Tidbyt WiFi now: %s%s", st.get("state"), f" on '{st['saved']}'" if st.get("saved") else "")
    nets = [n["ssid"] for n in st.get("networks", [])]
    if nets:
        print("Networks the Tidbyt heard:")
        for i, n in enumerate(nets, 1):
            print(f"  {i}. {n}")
    env = load_dotenv()  # shell env wins over .env (gitignored)
    ssid = a.ssid or env.get("TIDBYT_WIFI_SSID", "").strip()
    pw_env = env.get("TIDBYT_WIFI_PASSWORD")
    if ssid and not a.ssid:
        log.info("network from TIDBYT_WIFI_SSID: '%s'", ssid)
    if not ssid:
        ssid = input("WiFi network name (or number from the list): ").strip()
    if ssid.isdigit() and nets and 1 <= int(ssid) <= len(nets):
        ssid = nets[int(ssid) - 1]
    if not ssid:
        die("no network name given")
    if pw_env is not None and not a.ssid:
        pw = pw_env
        log.info("password from TIDBYT_WIFI_PASSWORD (%s, not logged)", "set" if pw else "empty = open network")
    else:
        pw = getpass.getpass(f"Password for '{ssid}' (hidden; empty for an open network): ")
    try:
        call("POST", "/api/v1/wifi", {"ssid": ssid, "password": pw})
    except urllib.error.HTTPError as e:
        die(f"the Tidbyt refused: HTTP {e.code} {e.read().decode()[:200]}")
    finally:
        pw = None
    log.info("sent; the Tidbyt is joining '%s' (password not logged)", ssid)
    for _ in range(40):
        time.sleep(0.5)
        st = call("GET", "/api/v1/wifi")
        if st.get("join") in ("ok", "failed"):
            break
    if st.get("join") == "ok":
        time.sleep(2)
        st = call("GET", "/api/v1/wifi")
        log.info("JOINED '%s': http://%s/  (%s) - saved on the Tidbyt", ssid, st.get("ip") or "?", st.get("host"))
    elif st.get("join") == "failed":
        die(f"couldn't join '{ssid}' (wrong password, or out of range). Nothing was saved.")
    else:
        die("no answer in 20s; check the Tidbyt's screen")


def cmd_connect(a: argparse.Namespace) -> None:
    """Merge Tidbyt hooks into a Claude Code settings file (shows the diff; --yes writes).

    Over WiFi (any non-localhost URL) the device is discovered first and the hooks carry the device token as
    a literal X-Tidbyt-Token header (settings.local.json is private to you; nothing is installed on the Mac)."""
    import json
    path = _settings_path(a.scope, a.dir)
    cfg = json.loads(path.read_text()) if path.exists() and path.read_text().strip() else {}
    _strip_tidbyt(cfg)  # idempotent: replace any older Tidbyt hooks
    host = a.host or socket.gethostname().split(".")[0]
    token: str | bool = a.token
    url = a.url
    pin: str | None = None
    if not _is_local(url) or a.pair:
        health = discover(url, need_token=False)
        known_pin = None if _is_local(url) else pinned_host(url)
        if not _is_local(url):
            up = url if a.http else https_upgrade(url, health)
            if known_pin and not up.startswith("https://"):
                # This Mac already trusts this Tidbyt's key: "no HTTPS" over unauthenticated plain HTTP means it is
                # restarting (HTTPS starts a few seconds after boot / after a new key) or someone is pretending.
                # Never fall back to plain HTTP (that would put tokens on the WiFi in cleartext).
                if a.http:
                    die("this Mac is connected to that Tidbyt over pinned HTTPS: not going back to plain HTTP "
                        "(disconnect first if you really mean it)")
                end = time.time() + CONNECT_HTTPS_WAIT
                while not up.startswith("https://") and time.time() < end:
                    log.warning("the Tidbyt answers without HTTPS, but this Mac has its key (pin %.12s…): waiting "
                                "(restarting?)", known_pin)
                    time.sleep(2)
                    try:
                        health = discover(url, need_token=False)
                        up = https_upgrade(url, health)
                    except SystemExit:
                        pass
                if not up.startswith("https://"):
                    die(f"STOP: this Mac knows that Tidbyt's HTTPS key, but whatever answers at {url} offers no HTTPS. "
                        "It may still be starting (try again in a minute), or something is impersonating it. Not "
                        "falling back to plain HTTP; no token was sent.")
            if up != url:
                log.info("the Tidbyt has HTTPS: using %s (hooks pinned to its key)", up)
            url = up
        if url.startswith("https://"):
            # Reuse a token only with the pin it was paired under, and only if the Tidbyt still has that key. A
            # token that only ever went over plain HTTP is not carried over: pairing again gives a fresh one.
            cp = connect_py()
            seen = cp.pinned_request(url.rstrip("/") + "/api/v1/health", None, timeout=5)[2]
            old = known_pins().get(url.rstrip("/"))
            if old and old != seen:
                log.warning("the Tidbyt's key changed since this Mac paired (rotated on the Tidbyt, or someone in the "
                            "middle): pairing again to trust the new key (old %.12s…, now %.12s…)", old, seen)
            pin = old if old == seen else None
            token = "" if a.pair or not pin else next((t for t in known_tokens(url) if token_works(url, t, pin)), "")
        else:
            # plain HTTP: only tokens that already travel in cleartext to this same Tidbyt (and the developer token)
            cands = known_tokens(url, plain_only=True)
            log.info("plain HTTP: trying %d token(s) this Mac already sends to %s in cleartext", len(cands), url)
            token = "" if a.pair else next((t for t in cands if token_works(url, t)), "")
        if token:
            log.info("token accepted: this Mac already has one the Tidbyt accepts (reusing it, not shown)")
        elif health.get("pair"):
            if not a.yes:
                print("This computer has no token the Tidbyt accepts" + (" over HTTPS" if url.startswith("https://") else "")
                      + ". Re-run with --yes to ask the Tidbyt to pair (you'll press ✕ on the controller after "
                      "checking the code); then the hooks are written.")
                return
            if url.startswith("https://"):
                try:
                    token, pin = connect_py().pair_pinned(url.rstrip("/"), host, say=lambda s: print(s, flush=True),
                                                          code_file=a.code_file)
                except connect_py().PinMismatch as e:
                    die(f"STOP: {e}")
            else:
                token = pair(url, host)
        else:
            die("the Tidbyt doesn't accept any token this Mac has, and its firmware can't pair: re-flash it")
        if url.startswith("https://"):
            health = json.loads(connect_py().pinned_request(url.rstrip("/") + "/api/v1/health", pin,
                                                            headers={"X-Tidbyt-Token": token}, timeout=5)[1])
        else:
            health = json.loads(urllib.request.urlopen(urllib.request.Request(
                url.rstrip("/") + "/api/v1/health", headers={"X-Tidbyt-Token": token}), timeout=5).read())
        if a.pin_ip and health.get("ip"):
            from urllib.parse import urlparse
            u = urlparse(url)
            url = u._replace(netloc=health["ip"] + (f":{u.port}" if u.port else "")).geturl()
            log.info("pinning the device IP in the hooks: %s (use a DHCP reservation so it never changes)", url)
    for ev, groups in hooks_config(url, host, token, pin=pin)["hooks"].items():
        cfg.setdefault("hooks", {}).setdefault(ev, []).extend(groups)
    log.info("connect scope=%s url=%s host=%s token=%s link=%s", a.scope, url, host,
             "literal (hidden)" if isinstance(token, str) else ("$TIDBYT_TOKEN" if token else "none"),
             f"HTTPS pinned {pin}" if pin else ("USB (trusted)" if _is_local(url) else "plain HTTP"))
    _apply_settings(path, cfg, a.yes, "connected to the Tidbyt", redact=token if isinstance(token, str) else None)
    drop_old_mcp(a.yes)


def cmd_disconnect(a: argparse.Namespace) -> None:
    """Remove only the Tidbyt hooks from a Claude Code settings file (shows the diff; --yes writes)."""
    import json
    path = _settings_path(a.scope, a.dir)
    if not path.exists():
        print(f"{path}: doesn't exist — nothing connected there")
        return
    cfg = json.loads(path.read_text() or "{}")
    n = _strip_tidbyt(cfg)
    log.info("disconnect scope=%s: %d tidbyt hook(s) found", a.scope, n)
    if not n:
        print(f"{path}: no Tidbyt hooks")
        return
    _apply_settings(path, cfg, a.yes, f"disconnected ({n} hooks removed)")
    drop_old_mcp(a.yes)


def cmd_where(a: argparse.Namespace) -> None:
    """Show which settings files currently connect Claude Code to the Tidbyt."""
    import json
    for scope in ("user", "project", "local"):
        path = _settings_path(scope, a.dir)
        n = 0
        if path.exists():
            try:
                cfg = json.loads(path.read_text() or "{}")
                n = sum(_is_tidbyt_hook(h) for gs in (cfg.get("hooks") or {}).values() for g in gs for h in g.get("hooks", []))
            except ValueError:
                log.warning("%s is not valid JSON", path)
        print(f"{scope:8s} {'CONNECTED' if n else '-':10s} {path}" + (f"  ({n} hooks)" if n else ""))


def cmd_hooks(a: argparse.Namespace) -> None:
    import json
    try:
        cfg = hooks_config(a.url, a.host or socket.gethostname().split(".")[0], a.token, pin=a.pin)
    except ValueError as e:
        die(f"{e}: pass --pin (the Tidbyt's health 'tls.pin'), or use `tb.py connect` (pairs and pins)")
    log.info("hooks for %s (host label %s, token=%s, pin=%s)", a.url, a.host or socket.gethostname().split(".")[0], a.token,
             a.pin or "-")
    print(json.dumps(cfg, indent=2))


def main() -> None:
    setup_logging()
    p = argparse.ArgumentParser(prog="tb", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("doctor").set_defaults(fn=cmd_doctor)
    w = sub.add_parser("wifi", help="give the Tidbyt your WiFi over USB (password typed hidden)")
    w.add_argument("--url", default="http://127.0.0.1:8064"); w.add_argument("--ssid")
    w.set_defaults(fn=cmd_wifi)
    sub.add_parser("deps").set_defaults(fn=cmd_deps)
    b = sub.add_parser("build"); b.add_argument("--env", default=DEFAULT_ENV); b.add_argument("--project")
    b.add_argument("--strict", action="store_true", help="fail when the shell-stack estimate is over budget")
    b.set_defaults(fn=cmd_build)
    sz = sub.add_parser("size", help="memory budgets of the last device build (IRAM, internal DRAM, PSRAM, app slot)")
    sz.add_argument("--env", default=DEFAULT_ENV); sz.set_defaults(fn=cmd_size)
    st = sub.add_parser("stack", help="static worst-case shell-task stack from the device build (ELF + GCC call graphs)")
    st.add_argument("--env", default=DEFAULT_ENV); st.add_argument("--top", type=int, default=5)
    st.add_argument("--budget", type=int, help="bytes (default: SHELL_STACK_BYTES - --margin)")
    st.add_argument("--margin", type=int, default=1024, help="headroom kept for what static analysis can't see")
    st.add_argument("--indirect-allowance", type=int, default=0, help="bytes charged per unresolved indirect call")
    st.add_argument("--build", action="store_true", help="rebuild first")
    st.add_argument("--host", action="store_true", help="also compare host (sim) vs xtensa frames")
    st.set_defaults(fn=cmd_stack)
    sm = sub.add_parser("smoke", help="post-flash soak: hammer every endpoint, check no reboot, floors, frames")
    sys.path.insert(0, str(ROOT / "tools"))
    import smoke as _smoke
    _smoke.add_args(sm)
    sm.set_defaults(fn=cmd_smoke)
    f = sub.add_parser("flash"); f.add_argument("--env", default=DEFAULT_ENV); f.add_argument("--project")
    f.add_argument("--no-backup-check", action="store_true"); f.set_defaults(fn=cmd_flash)
    m = sub.add_parser("monitor"); m.add_argument("--seconds", type=float, default=15)
    m.add_argument("--no-reset", action="store_true"); m.add_argument("--grep"); m.set_defaults(fn=cmd_monitor)
    i = sub.add_parser("ip"); i.add_argument("--seconds", type=float, default=20); i.set_defaults(fn=cmd_ip)
    b = sub.add_parser("backup", help="full flash backup (chunked, resumable, verified)")
    b.add_argument("--name", help="label for the file, e.g. stock-factory2")
    b.add_argument("--baud", type=int, default=230400)
    b.add_argument("--chunk", type=lambda v: int(v, 0), default=0x40000)
    b.add_argument("--retries", type=int, default=6)
    b.set_defaults(fn=cmd_backup)
    r = sub.add_parser("restore"); r.add_argument("--image", required=True)
    r.add_argument("--yes", action="store_true"); r.set_defaults(fn=cmd_restore)
    t = sub.add_parser("test"); t.add_argument("suite", nargs="?", default="all",
                                               choices=["unit", "integration", "e2e", "device", "all"]); t.set_defaults(fn=cmd_test)
    si = sub.add_parser("sim"); si.add_argument("sim_args", nargs=argparse.REMAINDER); si.set_defaults(fn=cmd_sim)
    sc = sub.add_parser("screen"); sc.add_argument("--host"); sc.add_argument("--scale", type=int, default=10)
    sc.add_argument("--serial", action="store_true", help="force USB serial instead of HTTP"); sc.set_defaults(fn=cmd_screen)
    pn = sub.add_parser("png"); pn.add_argument("ppm", nargs="+"); pn.add_argument("--scale", type=int, default=10)
    pn.set_defaults(fn=cmd_png)
    for name, fn, hlp in (("connect", cmd_connect, "add Tidbyt hooks to Claude Code settings"),
                          ("disconnect", cmd_disconnect, "remove Tidbyt hooks from Claude Code settings")):
        c = sub.add_parser(name, help=hlp)
        c.add_argument("--scope", choices=["local", "project", "user"], default="local",
                       help="local = <dir>/.claude/settings.local.json (default, just you, this project); "
                            "project = <dir>/.claude/settings.json (shared via git); user = ~/.claude/settings.json (every project)")
        c.add_argument("--dir", help="project directory (default: current)")
        c.add_argument("--url", default="http://127.0.0.1:8064"); c.add_argument("--host")
        c.add_argument("--token", action="store_true", help="localhost only: send $TIDBYT_TOKEN (WiFi URLs always send the device token)")
        c.add_argument("--pin-ip", action="store_true", help="WiFi: write the device's current IP instead of the .local name")
        c.add_argument("--yes", action="store_true", help="write (default: show diff only)")
        c.add_argument("--pair", action="store_true", help="get this computer its own token: approve with ✕ on the Tidbyt")
        c.add_argument("--http", action="store_true", help="plain HTTP even if the Tidbyt has HTTPS (not recommended)")
        c.add_argument("--code-file", help="HTTPS pairing: read the code SHOWN ON THE TIDBYT from this file (default: ask "
                                            "on the terminal, else print ENTER CODE <path> and wait for it there)")
        c.set_defaults(fn=fn)
    wh = sub.add_parser("where", help="which settings files connect Claude Code to the Tidbyt")
    wh.add_argument("--dir"); wh.set_defaults(fn=cmd_where)
    hk = sub.add_parser("hooks", help="print a Claude Code hooks block for a Tidbyt URL")
    hk.add_argument("--url", default="http://127.0.0.1:8064"); hk.add_argument("--host")
    hk.add_argument("--token", action="store_true", help="send X-Tidbyt-Token from $TIDBYT_TOKEN")
    hk.add_argument("--pin", help="https:// URLs: the Tidbyt's key pin (base64 SHA-256, from its health 'tls.pin')")
    hk.set_defaults(fn=cmd_hooks)
    br = sub.add_parser("bridge", help="USB tether bridge: http://127.0.0.1:8064 <-> Tidbyt serial")
    br.add_argument("bridge_args", nargs=argparse.REMAINDER); br.set_defaults(fn=cmd_bridge)
    he = sub.add_parser("health"); he.add_argument("--host"); he.add_argument("--serial", action="store_true")
    he.set_defaults(fn=cmd_health)
    dp = sub.add_parser("display", help="this unit's LED colour order over USB (panels wired differently)")
    dp.add_argument("--order", choices=["rgb", "rbg", "grb", "gbr", "brg", "bgr"],
                    help="which colour each panel wire gets: rgb = normal; brg fixes orange-shows-purple panels")
    dp.set_defaults(fn=cmd_display)
    a = p.parse_args()
    log.info("tb %s", " ".join(sys.argv[1:]))
    if a.cmd in PORT_COMMANDS:
        with port_free():
            a.fn(a)
    else:
        a.fn(a)


if __name__ == "__main__":
    main()
