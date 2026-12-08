"""Memory budgets for the device build (`tb.py build` runs it; `tb.py size` on its own).

The ESP32's scarce memories are fixed at link time, so a regression is visible in the ELF before it ever runs:
  IRAM   128 KB of fast code RAM (interrupt handlers, flash-cache-off code). Nearly full; ordinary code lives in flash.
  DRAM   static internal data + bss. Everything here is taken before Bluetooth / WiFi / the panel's DMA buffers
         allocate at runtime, so every KB here is a KB less heap headroom (device health: heap_min_internal).
  APP    the firmware image vs its OTA slot (two slots in 8 MB flash).
  PSRAM  static .ext_ram.bss (reported, not budgeted: 4 MB).
Each build is compared with the previous one (logs/size-last.json) so growth is logged with its delta."""
from __future__ import annotations

import json
import os
import shutil
import subprocess
from dataclasses import dataclass, field
from pathlib import Path

IRAM_TOTAL = 128 * 1024
# (warn, fail) thresholds
IRAM_FREE_MIN = (4096, 2048)          # bytes of IRAM that must stay free
DRAM_STATIC_MAX = (88 * 1024, 96 * 1024)  # data + bss in internal RAM
APP_SLOT_PCT_MAX = (75.0, 90.0)       # image size as % of the OTA slot


@dataclass
class Sizes:
    iram: int
    dram_data: int
    dram_bss: int
    psram_bss: int
    flash_code: int
    flash_rodata: int
    app_image: int = 0
    app_slot: int = 0

    @property
    def dram(self) -> int:
        return self.dram_data + self.dram_bss


@dataclass
class Report:
    sizes: Sizes
    warnings: list[str] = field(default_factory=list)
    failures: list[str] = field(default_factory=list)
    lines: list[str] = field(default_factory=list)

    @property
    def ok(self) -> bool:
        return not self.failures


def parse_size_a(text: str) -> Sizes:
    """`xtensa-esp32-elf-size -A firmware.elf` → section totals."""
    sec: dict[str, int] = {}
    for line in text.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[0].startswith(".") and parts[1].isdigit():
            sec[parts[0]] = sec.get(parts[0], 0) + int(parts[1])
    iram = sum(v for k, v in sec.items() if k.startswith(".iram0.") and k != ".iram0.bss")
    return Sizes(iram=iram, dram_data=sec.get(".dram0.data", 0), dram_bss=sec.get(".dram0.bss", 0),
                 psram_bss=sec.get(".ext_ram.bss", 0), flash_code=sec.get(".flash.text", 0),
                 flash_rodata=sec.get(".flash.rodata", 0))


def app_slot_size(partitions_csv: Path) -> int:
    """Size of the first app partition (ota_0 / factory) from the partition table CSV."""
    for line in partitions_csv.read_text().splitlines():
        cols = [c.strip() for c in line.split("#")[0].split(",")]
        if len(cols) >= 5 and cols[1] == "app":
            return int(cols[4], 0)
    return 0


def check(s: Sizes, prev: dict | None = None) -> Report:
    r = Report(s)
    kb = lambda b: f"{b / 1024:.1f} KB"  # noqa: E731

    def delta(key: str, now: int) -> str:
        if not prev or key not in prev:
            return ""
        d = now - prev[key]
        return f" ({'+' if d >= 0 else ''}{d} B since last build)" if d else " (unchanged)"

    iram_free = IRAM_TOTAL - s.iram
    r.lines.append(f"IRAM   {kb(s.iram)} of {kb(IRAM_TOTAL)}, {iram_free} B free{delta('iram', s.iram)}")
    if iram_free < IRAM_FREE_MIN[1]:
        r.failures.append(f"IRAM: only {iram_free} B free (budget keeps {IRAM_FREE_MIN[1]} B): move code out of IRAM_ATTR")
    elif iram_free < IRAM_FREE_MIN[0]:
        r.warnings.append(f"IRAM: {iram_free} B free, under {IRAM_FREE_MIN[0]} B")
    r.lines.append(f"DRAM   static {kb(s.dram)} (data {kb(s.dram_data)} + bss {kb(s.dram_bss)}), budget "
                   f"{kb(DRAM_STATIC_MAX[1])}{delta('dram', s.dram)}")
    if s.dram > DRAM_STATIC_MAX[1]:
        r.failures.append(f"DRAM: static {s.dram} B over {DRAM_STATIC_MAX[1]} B: put big state in PSRAM (EXT_RAM_BSS_ATTR)")
    elif s.dram > DRAM_STATIC_MAX[0]:
        r.warnings.append(f"DRAM: static {s.dram} B, over the {DRAM_STATIC_MAX[0]} B warning line")
    r.lines.append(f"PSRAM  static {kb(s.psram_bss)}{delta('psram', s.psram_bss)}")
    r.lines.append(f"FLASH  code {kb(s.flash_code)} + rodata {kb(s.flash_rodata)}")
    if s.app_image and s.app_slot:
        pct = 100.0 * s.app_image / s.app_slot
        r.lines.append(f"APP    image {kb(s.app_image)} of a {kb(s.app_slot)} slot ({pct:.0f}%){delta('app', s.app_image)}")
        if pct > APP_SLOT_PCT_MAX[1]:
            r.failures.append(f"APP: image is {pct:.0f}% of its OTA slot (budget {APP_SLOT_PCT_MAX[1]:.0f}%)")
        elif pct > APP_SLOT_PCT_MAX[0]:
            r.warnings.append(f"APP: image is {pct:.0f}% of its OTA slot")
    return r


def size_tool() -> str:
    for c in ["~/.platformio/packages/toolchain-xtensa-esp-elf/bin/xtensa-esp32-elf-size",
              "~/.platformio/packages/toolchain-xtensa-esp32/bin/xtensa-esp32-elf-size"]:
        p = os.path.expanduser(c)
        if os.path.exists(p):
            return p
    return shutil.which("xtensa-esp32-elf-size") or "xtensa-esp32-elf-size"


def analyse(root: Path, env: str, partitions: str = "boards/default_8mb.csv") -> Report:
    build = root / ".pio" / "build" / env
    out = subprocess.run([size_tool(), "-A", str(build / "firmware.elf")], capture_output=True, text=True, check=True).stdout
    s = parse_size_a(out)
    binf = build / "firmware.bin"
    s.app_image = binf.stat().st_size if binf.exists() else 0
    pt = root / partitions
    s.app_slot = app_slot_size(pt) if pt.exists() else 0
    last = root / "logs" / "size-last.json"
    prev = None
    try:
        prev = json.loads(last.read_text())
    except (OSError, ValueError):
        pass
    r = check(s, prev)
    last.parent.mkdir(exist_ok=True)
    last.write_text(json.dumps({"iram": s.iram, "dram": s.dram, "psram": s.psram_bss, "app": s.app_image}))
    return r
