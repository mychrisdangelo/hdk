#!/usr/bin/env python3
"""Static worst-case stack estimate for the shell task (the task that runs the core), from the device build.

Sources, merged into one call graph keyed by address:
  * the ELF disassembly (xtensa objdump): on the ESP32's windowed ABI every function starts with `entry a1, N` and
    N IS its stack frame (register spill area included), so this gives every frame and direct call of the whole
    firmware — including code we don't compile: cJSON (IDF json component), newlib printf (ESP_LOGx → vprintf →
    _vfprintf_r = 800 bytes), FreeRTOS, NVS. objdump can lose sync for a few instructions after Xtensa alignment
    padding (~3% of call edges missed in our code), hence:
  * GCC's own call graph for src/ (-fcallgraph-info=su → .ci, -fstack-usage → .su, from src/CMakeLists.txt): exact
    edges + frames for our code, and which of our functions make indirect calls. Static functions are matched to
    the ELF by (file, name) through the symbol table's STT_FILE entries.

Indirect calls (`callxN aR`):
  * `l32r aR, <literal>` before the callx = a long call (-mlongcalls) to a known function: resolved.
  * `l32i aR, aS, OFF` before the callx in src/core = a call through a struct field: OFF is looked up in every
    app_def_t APP_* table (core/apps/registry.c) in .rodata, giving that field's function in each app.
  * shell transports: the functions given to shell_register_transport() in src/platform/esp32/*.c.
  * a curated table (INDIRECT) for library dispatch we know: ESP_LOG's vprintf, newlib FILE writes, cJSON's
    allocator hooks.
  * anything else is reported as unresolved, with --indirect-allowance bytes charged per function (default 0).
Recursion: back edges are cut and reported; known bounded recursions (cJSON parse_value: JSON_MAX_DEPTH) are charged
cycle cost × bound. Calls to abort/assert/panic are ignored (the task is dead anyway).

Pure standard library. Used by `tb.py stack` (and `tb.py build`, as a warning) and test/integration/test_stackcheck.py.
"""
from __future__ import annotations

import re
import struct
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

# FreeRTOS on the ESP32 keeps the interrupted context (XT_STK_FRMSZ ≈ 0x100 with the windowed extra save area) and
# the coprocessor save area (XT_CP_SIZE ≈ 100: the core uses the FPU) on the task's own stack, plus alignment.
RTOS_RESERVE = 512
ROM_FRAME = 64  # functions in mask ROM (libgcc helpers, string functions): not in the disassembly; small leaves

# Library indirect calls we know the targets of (caller → possible targets).
INDIRECT = {
    "esp_log_writev": ["vprintf"],                  # s_log_print_func defaults to vprintf
    "esp_log_write": ["vprintf"],
    "__sfvwrite_r": ["__swrite", "__sflush_r"],      # newlib FILE: fp->_write
    "__sflush_r": ["__swrite"],
    "_fflush_r": ["__sflush_r"],
    "__swrite": ["_write_r"],
    "cJSON_ParseWithLengthOpts": ["psram_malloc", "free"],  # global_hooks (cJSON_InitHooks in shell.c)
    "cJSON_ParseWithOpts": ["psram_malloc", "free"],
    "cJSON_New_Item": ["psram_malloc"],
    "cJSON_Delete": ["free"],
    "print": ["psram_malloc", "free", "realloc"],
    "ensure": ["psram_malloc", "free", "realloc"],
    "cJSON_strdup": ["psram_malloc"],
    "parse_string": ["psram_malloc", "free"],
    "parse_value": ["psram_malloc", "free"],
    "_vfprintf_r": ["__sprint_r", "__sfvwrite_r"],  # newlib's output callbacks
    "_svfprintf_r": ["__ssprint_r"],
}
# Bounded recursion: function at the head of the cycle → most repetitions.
RECURSION_BOUND = {"parse_value": 24, "parse_object": 24, "parse_array": 24,   # JSON_MAX_DEPTH (core/jsontrim.h)
                   "print_value": 8, "print_object": 8, "print_array": 8,     # objects the core builds: ≤ 6 deep
                   "cJSON_Delete": 24,
                   "_vfprintf_r": 2}  # unbuffered stdout: _vfprintf_r → __sbprintf → _vfprintf_r once more
# Calls to these never return (assert / abort / panic): their stack doesn't matter, the task is dead anyway.
NORETURN = {"__assert_func", "abort", "esp_system_abort", "panic_abort", "__stack_chk_fail", "_esp_error_check_failed",
            "esp_restart", "__assert", "vPortAssertIfInISR"}
GARBAGE_OPS = {"excw", "ill", "ill.n", ".byte", "rfde", "rfwo", "rfwu"}

FUNC_RE = re.compile(r"^([0-9a-f]{8}) <([^>]+)>:$")
INSN_RE = re.compile(r"^\s*([0-9a-f]{8}):\s+(\S+)\s*(.*)$")
TARGET_RE = re.compile(r"^([0-9a-f]{8}) <([^>]+?)(\+0x[0-9a-f]+)?>")
LIT_RE = re.compile(r"\(([0-9a-f]{8}) <([^>+]+)>\)")
NO_DEST = re.compile(r"^(s8i|s16i|s32i|s32i\.n|s32e|s32c1i|ssi|ssip|ssx|ssxp|b[\w.]*|j|jx|call[\w.]*|ret[\w.]*|entry|nop[\w.]*|"
                     r"memw|isync|rsync|esync|dsync|extw|wsr\.\w+|wur\.\w+|xsr\.\w+|loop\w*|ill|break\w*|syscall|"
                     r"simcall|waiti|rfe|rfi|rfwo|rfwu|rfde|dhwb\w*|dhi|dii|dpfr\w*|ihi|iii|ipf|lddec|ldinc)$")


@dataclass
class Func:
    addr: int
    name: str
    frame: int | None = None          # `entry a1, N`; None = call0 code / not windowed
    calls: set[int] = field(default_factory=set)
    unresolved: int = 0               # indirect calls not resolved (yet)
    callx_offsets: list[int] = field(default_factory=list)  # struct-field offsets the unresolved callx loaded from
    callx_sites: int = 0
    rom: bool = False                 # not in the ELF's code (mask ROM): frame = ROM_FRAME guess
    dynamic: bool = False             # alloca / VLA (from .ci): frame is a lower bound
    src: str = ""                     # our source file (from .ci), "" for libraries


def parse_disasm(text: str) -> dict[int, Func]:
    funcs: dict[int, Func] = {}
    cur: Func | None = None
    regs: dict[str, int] = {}   # register → function address loaded by l32r
    offs: dict[str, int] = {}   # register → offset it was loaded from (l32i aR, aS, OFF)
    for line in text.splitlines():
        m = FUNC_RE.match(line)
        if m:
            cur = Func(int(m.group(1), 16), m.group(2))
            funcs[cur.addr] = cur
            regs, offs = {}, {}
            continue
        if cur is None:
            continue
        m = INSN_RE.match(line)
        if not m:
            continue
        op, rest = m.group(2), m.group(3)
        if op in GARBAGE_OPS or op.startswith("{"):  # padding / literals decoded as code (objdump resyncs after)
            regs, offs = {}, {}
            continue
        ops = [o.strip() for o in rest.split(",") if o.strip()]
        if op.startswith("callx") and ops and ops[0] == "a0":  # never compiled C (a0 = return address): garbage
            continue
        if op == "entry" and cur.frame is None and len(ops) >= 2:
            cur.frame = int(ops[1].split()[0], 0)
        elif op in ("call0", "call4", "call8", "call12"):
            t = TARGET_RE.match(rest)
            if t:
                cur.calls.add(int(t.group(1), 16))
        elif op in ("callx0", "callx4", "callx8", "callx12"):
            cur.callx_sites += 1
            r = ops[0].split()[0] if ops else ""
            if r in regs:
                cur.calls.add(regs[r])
            else:
                cur.unresolved += 1
                if r in offs:
                    cur.callx_offsets.append(offs[r])
        elif op == "j":
            t = TARGET_RE.match(rest)
            if t and not t.group(3) and int(t.group(1), 16) != cur.addr:  # tail jump into another function
                cur.calls.add(int(t.group(1), 16))
        dest = ops[0].split()[0] if ops else ""
        if op == "l32r" and ops:
            lit = LIT_RE.search(rest)
            offs.pop(dest, None)
            if lit:
                regs[dest] = int(lit.group(1), 16)
            else:
                regs.pop(dest, None)
        elif op in ("l32i", "l32i.n") and len(ops) >= 3:
            regs.pop(dest, None)
            try:
                offs[dest] = int(ops[2], 0)
            except ValueError:
                offs.pop(dest, None)
        elif ops and not NO_DEST.match(op):
            regs.pop(dest, None)
            offs.pop(dest, None)
    return funcs


# ---------------------------------------------------------------- minimal ELF32 reader (symbols + data)

@dataclass
class Sym:
    name: str
    value: int
    size: int
    type: int      # 1 object, 2 func, 4 file
    local: bool
    file: str      # the STT_FILE in force (local symbols only)


def read_elf(path: Path):
    """Returns (symbols, read(addr, n) -> bytes | None)."""
    data = path.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 1:
        raise ValueError(f"{path}: not an ELF32 file")
    e_shoff, = struct.unpack_from("<I", data, 0x20)
    e_shentsize, e_shnum, _ = struct.unpack_from("<HHH", data, 0x2E)
    secs = []
    for i in range(e_shnum):
        _, typ, _, addr, off, size, link, _, _, _ = struct.unpack_from("<10I", data, e_shoff + i * e_shentsize)
        secs.append(dict(type=typ, addr=addr, off=off, size=size, link=link))
    syms: list[Sym] = []
    for s in secs:
        if s["type"] != 2:  # SHT_SYMTAB
            continue
        strtab = secs[s["link"]]
        cur_file = ""
        for k in range(s["size"] // 16):
            st_name, st_value, st_size, st_info, _, _ = struct.unpack_from("<IIIBBH", data, s["off"] + k * 16)
            end = data.index(b"\0", strtab["off"] + st_name)
            name = data[strtab["off"] + st_name:end].decode("latin-1")
            typ, local = st_info & 0xF, (st_info >> 4) == 0
            if typ == 4:
                cur_file = name
            syms.append(Sym(name, st_value, st_size, typ, local, cur_file if local else ""))

    def read(addr: int, n: int) -> bytes | None:
        for s in secs:
            if s["type"] == 1 and s["addr"] and s["addr"] <= addr and addr + n <= s["addr"] + s["size"]:  # PROGBITS
                o = s["off"] + addr - s["addr"]
                return data[o:o + n]
        return None
    return syms, read


def table_slots(syms: list[Sym], read, funcs: dict[int, Func], pattern: str = r"^APP_[A-Z0-9_]+$") -> dict[int, set[int]]:
    """{offset: function addresses} over every data object named like pattern (the core's app_def_t registry)."""
    out: dict[int, set[int]] = {}
    rx = re.compile(pattern)
    for s in syms:
        if s.type != 1 or not s.size or not rx.match(s.name):
            continue
        blob = read(s.value, s.size)
        for k in range(0, len(blob or b"") - 3, 4):
            w, = struct.unpack_from("<I", blob, k)
            if w in funcs:
                out.setdefault(k, set()).add(w)
    return out


def parse_ci(paths) -> dict[str, dict]:
    """GCC -fcallgraph-info=su (.ci, VCG) → {title: {name, frame, qual, file, calls: set(titles), indirect}} for the
    functions DEFINED in those files. Titles are "file.c:name" for static functions, "name" for global ones."""
    out: dict[str, dict] = {}
    for p in paths:
        parse_ci_text(Path(p).read_text(errors="replace"), out)
    return out


def parse_ci_text(text: str, out: dict | None = None) -> dict[str, dict]:
    out = {} if out is None else out
    for m in re.finditer(r'node: \{ title: "([^"]+)" label: "([^"]*)"', text):
        parts = m.group(2).split("\\n")
        fm = re.match(r"(\d+) bytes \(([^)]*)\)", parts[2]) if len(parts) > 2 else None
        if not fm:
            continue  # a callee declared elsewhere
        out[m.group(1)] = {"name": parts[0], "frame": int(fm.group(1)), "qual": fm.group(2),
                           "file": parts[1].split(":")[0], "calls": set(), "indirect": False}
    for m in re.finditer(r'edge: \{ sourcename: "([^"]+)" targetname: "([^"]+)"', text):
        s, t = m.group(1), m.group(2)
        if s in out:
            if t == "__indirect_call":
                out[s]["indirect"] = True
            else:
                out[s]["calls"].add(t)
    return out


def parse_su(paths) -> dict[str, tuple[int, str, str]]:
    """{function: (bytes, qualifier, file)} from GCC/clang .su files. Name collisions keep the larger frame."""
    out: dict[str, tuple[int, str, str]] = {}
    for p in paths:
        for line in Path(p).read_text(errors="replace").splitlines():
            parts = line.split("\t")
            if len(parts) < 3 or not parts[1].isdigit():
                continue
            loc, n, qual = parts[0], int(parts[1]), parts[2]
            fn = loc.rsplit(":", 1)[-1]  # gcc "src/core/router.c:183:6:router_handle" · clang "src/core/router.c:183:router_handle"
            if fn not in out or n > out[fn][0]:
                out[fn] = (n, qual, loc.split(":", 1)[0])
    return out


# ---------------------------------------------------------------- graph

@dataclass
class Report:
    entry: str
    total: int
    path: list[tuple[str, int, str]]  # (function, frame, notes) from the entry down
    unresolved: list[tuple[str, int]]  # functions on the worst path with unresolved indirect calls
    unknown: list[str]                 # ROM callees (guessed frames) on the worst path


class Graph:
    def __init__(self, funcs: dict[int, Func], syms: list[Sym] | None = None, indirect_allowance: int = 0):
        self.f = funcs
        self.allow = indirect_allowance
        self.cycles: set[str] = set()
        self.by_name: dict[str, list[int]] = {}
        for a, fn in funcs.items():
            self.by_name.setdefault(fn.name, []).append(a)
        self.globals: dict[str, int] = {}
        self.locals: dict[tuple[str, str], int] = {}  # (file basename, name) → address
        for s in syms or []:
            if s.type == 2 and s.value in funcs:
                if s.local:
                    self.locals[(Path(s.file).name, s.name)] = s.value
                else:
                    self.globals[s.name] = s.value
        self._pseudo = -1
        self.extra: dict[int, tuple[int, int]] = {}
        self.assumed: set[int] = set()  # indirect calls charged as "any app callback"

    def addrs(self, name: str) -> list[int]:
        return self.by_name.get(name, [])

    def resolve(self, name: str) -> list[int]:
        """A global name: exact symbol, else any function so named, else GCC's clones (name$constprop$0 …)."""
        if name in self.globals:
            return [self.globals[name]]
        if name in self.by_name:
            return self.by_name[name]
        return [a for n, aa in self.by_name.items() if n.startswith(name + "$") for a in aa]

    def resolve_title(self, title: str) -> list[int]:
        """A .ci title: "src/core/menu.c:press" (static: that file's own) or "router_handle" (global)."""
        if ":" in title:
            file, name = title.rsplit(":", 1)
            base = Path(file).name
            if (base, name) in self.locals:
                return [self.locals[(base, name)]]
            clones = [a for (f, n), a in self.locals.items() if f == base and n.startswith(name + "$")]
            return clones or self.resolve(name)
        return self.resolve(title)

    def pseudo(self, name: str) -> int:
        """A callee with no code in the ELF (mask ROM): one small node per name."""
        if name in self.by_name and self.f[self.by_name[name][0]].rom:
            return self.by_name[name][0]
        a = self._pseudo
        self._pseudo -= 1
        self.f[a] = Func(a, name, ROM_FRAME, rom=True)
        self.by_name.setdefault(name, []).insert(0, a)
        return a

    def merge_ci(self, ci: dict[str, dict]) -> dict:
        st = {"ci_functions": 0, "ci_edges_added": 0, "frame_mismatch": [], "ci_not_in_elf": 0}
        for title, d in ci.items():
            addrs = self.resolve_title(title)
            if not addrs:
                st["ci_not_in_elf"] += 1  # inlined everywhere / dropped by the linker
                continue
            st["ci_functions"] += 1
            for a in addrs:
                fn = self.f[a]
                if fn.frame is not None and fn.frame != d["frame"]:
                    st["frame_mismatch"].append((title, fn.frame, d["frame"]))
                fn.frame = max(fn.frame or 0, d["frame"])
                fn.dynamic = "dynamic" in d["qual"]
                fn.src = d["file"]
                for t in d["calls"]:
                    for ta in self.resolve_title(t) or [self.pseudo(t.rsplit(":", 1)[-1])]:
                        if ta not in fn.calls:
                            fn.calls.add(ta)
                            st["ci_edges_added"] += 1
                if d["indirect"] and not fn.unresolved:
                    fn.unresolved = 1  # objdump lost the callx: the compiler says there is one
        return st

    def add_targets(self, a: int, targets) -> int:
        fn, n = self.f[a], 0
        for t in targets:
            if t not in fn.calls:
                fn.calls.add(t)
                n += 1
        fn.unresolved = 0
        fn.callx_offsets = []
        return n

    def apply_curated(self, table=INDIRECT) -> int:
        n = 0
        for caller, targets in table.items():
            addrs = [a for t in targets for a in self.resolve(t)]
            for a in self.addrs(caller):
                if addrs and self.f[a].unresolved:
                    n += self.add_targets(a, addrs)
        return n

    def apply_tables(self, slots: dict[int, set[int]]) -> int:
        """Our functions whose callx loads from a struct offset that is a function-pointer field of the app tables."""
        n = 0
        every = set().union(*slots.values()) if slots else set()
        for a, fn in list(self.f.items()):
            if not fn.unresolved or "/core/" not in fn.src:
                continue
            targets = set().union(*(slots.get(o, set()) for o in fn.callx_offsets))
            if fn.unresolved > len(fn.callx_offsets):  # objdump lost a load: any app callback (conservative)
                targets |= every
                self.assumed.add(a)
            if targets:
                n += self.add_targets(a, targets)
        return n

    def frame(self, a: int) -> int:
        fn = self.f.get(a)
        if fn is None or fn.rom:
            return ROM_FRAME
        return (fn.frame or 0) + (self.allow if fn.unresolved else 0)

    def worst(self, entry: str | int) -> Report | None:
        """Deepest path from a function (name, .ci title or address)."""
        if isinstance(entry, int):
            roots = [entry] if entry in self.f else []
            entry = self.f[entry].name if roots else hex(entry)
        else:
            roots = self.resolve(entry) or self.resolve_title(entry)
        if not roots:
            return None
        memo: dict[int, tuple[int, int | None]] = {}
        onstack: dict[int, int] = {}
        cyc_cost: dict[int, int] = {}

        def visit(a: int, depth: int) -> int:
            if a in memo:
                return memo[a][0]
            fn = self.f.get(a)
            own = self.frame(a)
            if fn is None:
                memo[a] = (own, None)
                return own
            onstack[a] = depth
            best, nxt = 0, None
            for c in sorted(fn.calls):
                if c in self.f and self.f[c].name in NORETURN:
                    continue
                if c in onstack:  # recursion: cut the back edge, remember the cycle's cost
                    self.cycles.add(f"{self.f[c].name} <- {fn.name}")
                    cyc_cost[c] = max(cyc_cost.get(c, 0), depth + own - onstack[c])
                    continue
                v = visit(c, depth + own)
                if v > best:
                    best, nxt = v, c
            del onstack[a]
            extra = 0
            if a in cyc_cost:
                bound = RECURSION_BOUND.get(fn.name.split("$")[0], 1)
                extra = cyc_cost[a] * (bound - 1)
                if extra:
                    self.extra[a] = (extra, bound)
            memo[a] = (own + best + extra, nxt)
            return memo[a][0]

        old = sys.getrecursionlimit()
        sys.setrecursionlimit(max(old, 20000))
        try:
            root = max(roots, key=lambda r: visit(r, 0))
        finally:
            sys.setrecursionlimit(old)
        path, unresolved, unknown = [], [], []
        a: int | None = root
        seen = set()
        while a is not None and a not in seen:
            seen.add(a)
            fn = self.f.get(a)
            name = fn.name if fn else f"0x{a:08x}"
            notes = []
            if fn is None or fn.rom:
                notes.append("ROM, guessed")
                unknown.append(name)
            if fn and fn.dynamic:
                notes.append("DYNAMIC frame")
            if fn and fn.unresolved:
                notes.append(f"{fn.unresolved} unresolved indirect call(s)")
                unresolved.append((fn.name, fn.unresolved))
            if a in self.extra:
                notes.append(f"recursion x{self.extra[a][1]}: +{self.extra[a][0]}")
            if a in self.assumed:
                notes.append("an indirect call charged as any app callback")
            if fn and fn.src:
                notes.insert(0, Path(fn.src).name)
            path.append((name, self.frame(a), ", ".join(notes)))
            a = memo.get(a, (0, None))[1]
        return Report(entry, memo[root][0], path, unresolved, unknown)


def objdump(elf: Path, tool: str) -> str:
    return subprocess.run([tool, "-d", "--no-show-raw-insn", str(elf)], capture_output=True, text=True, check=True).stdout


def transports_from_source(root: Path) -> list[str]:
    """.ci-style titles ("http_wifi.c:on_reply") of the functions handed to shell_register_transport()."""
    titles = []
    for p in sorted((root / "src" / "platform" / "esp32").glob("*.c")):
        titles += [f"{p.name}:{n}" for n in re.findall(r"shell_register_transport\(\s*\w+\s*,\s*(\w+)\s*\)", p.read_text())]
    return titles


def build_graph(elf: Path, objdump_tool: str, root: Path, ci: dict | None = None,
                indirect_allowance: int = 0) -> tuple[Graph, dict]:
    funcs = parse_disasm(objdump(elf, objdump_tool))
    syms, read = read_elf(elf)
    g = Graph(funcs, syms, indirect_allowance)
    info: dict = {"functions": len(funcs), "callx": sum(f.callx_sites for f in funcs.values()),
                  "unresolved_before": sum(1 for f in funcs.values() if f.unresolved)}
    if ci:
        info.update(g.merge_ci(ci))
    info["curated_edges"] = g.apply_curated()
    slots = table_slots(syms, read, funcs)
    info["app_table_fields"] = len(slots)
    info["app_edges"] = g.apply_tables(slots)
    transports = [a for t in transports_from_source(root) for a in g.resolve_title(t)]
    # shell.c's only function pointers are s_reply[transport] (run_effects / on_request, wherever GCC inlined them)
    info["transport_edges"] = sum(g.add_targets(a, transports) for a, fn in list(g.f.items())
                                  if fn.unresolved and fn.src.endswith("platform/esp32/shell.c"))
    info["unresolved_after"] = sum(1 for f in funcs.values() if f.unresolved)
    return g, info


# ---------------------------------------------------------------- the report `tb.py stack` prints

# What the shell task calls into (the per-entry table). shell_task itself is the real root: it covers all of them.
ENTRY_POINTS = ["router_handle", "app_on_pad_press", "app_on_tick", "app_render", "app_on_request_closed",
                "run_effects", "sync_net", "clients_save"]


def shell_stack_bytes(root: Path) -> int:
    m = re.search(r"#define\s+SHELL_STACK_BYTES\s+(\d+)", (root / "src" / "core" / "core.h").read_text())
    if not m:
        raise ValueError("SHELL_STACK_BYTES not found in src/core/core.h")
    return int(m.group(1))


def default_objdump() -> str:
    import glob
    import shutil
    for pat in ["~/.platformio/packages/toolchain-xtensa-esp-elf/bin/xtensa-esp-elf-objdump",
                "~/.platformio/packages/toolchain-xtensa-esp32/bin/xtensa-esp32-elf-objdump"]:
        hits = glob.glob(str(Path(pat).expanduser()))
        if hits:
            return hits[0]
    return shutil.which("xtensa-esp-elf-objdump") or shutil.which("xtensa-esp32-elf-objdump") or "xtensa-esp-elf-objdump"


@dataclass
class Analysis:
    stack: int                       # SHELL_STACK_BYTES
    reserve: int                     # RTOS_RESERVE
    budget: int                      # fail above this (estimate = worst + reserve)
    worst: Report                    # from shell_task
    branches: list[Report]           # worst path through each direct callee of shell_task, deepest first
    entries: dict[str, Report]
    info: dict

    @property
    def estimate(self) -> int:
        return self.worst.total + self.reserve

    @property
    def ok(self) -> bool:
        return self.estimate <= self.budget


def analyse(root: Path, env: str = "tidbyt", objdump_tool: str | None = None, budget: int | None = None,
            margin: int = 1024, indirect_allowance: int = 0, entry: str = "shell_task") -> Analysis:
    import glob
    build = root / ".pio" / "build" / env
    elf = build / "firmware.elf"
    if not elf.exists():
        raise FileNotFoundError(f"{elf} missing: build first (python3 tools/tb.py build)")
    ci_files = glob.glob(str(build / "src" / "**" / "*.ci"), recursive=True)
    ci = parse_ci(ci_files)
    g, info = build_graph(elf, objdump_tool or default_objdump(), root, ci, indirect_allowance)
    info["ci_files"] = len(ci_files)
    stack = shell_stack_bytes(root)
    worst = g.worst(entry)
    if worst is None:
        raise ValueError(f"{entry} not found in {elf}")
    root_addr = (g.resolve(entry) or g.resolve_title(entry))[0]
    branches = [r for c in g.f[root_addr].calls if (r := g.worst(c))]
    own = g.frame(root_addr)
    for r in branches:  # shown from the entry: add its own frame
        r.total += own
        r.path.insert(0, (entry, own, ""))
    branches.sort(key=lambda r: -r.total)
    entries = {e: r for e in ENTRY_POINTS if (r := g.worst(e))}
    info["cycles"] = sorted(g.cycles)
    return Analysis(stack, RTOS_RESERVE, budget if budget is not None else stack - margin, worst, branches, entries, info)


def format_report(a: Analysis, top: int = 5, full: bool = True) -> list[str]:
    out = [f"shell task stack {a.stack} B; worst static path {a.worst.total} B + RTOS reserve {a.reserve} B = "
           f"{a.estimate} B -> ~{a.stack - a.estimate} B free (budget {a.budget} B: {'OK' if a.ok else 'OVER'})"]
    out.append("per core entry point (worst path below it, without the shell's own frames):")
    for e, r in sorted(a.entries.items(), key=lambda kv: -kv[1].total):
        out.append(f"  {r.total:6d}  {e}")
    if full:
        out.append(f"worst path from {a.worst.entry} (frame / running total / function / notes):")
        tot = 0
        for name, fr, note in a.worst.path:
            tot += fr
            out.append(f"  {fr:5d} {tot:6d}  {name}{'  [' + note + ']' if note else ''}")
    out.append(f"top {top} branches of {a.worst.entry}:")
    for r in a.branches[:top]:
        names = [p[0] for p in r.path]
        short = " > ".join(names[:7]) + (f" > … ({len(names) - 7} more)" if len(names) > 7 else "")
        out.append(f"  {r.total:6d}  {short}")
    i = a.info
    out.append(f"graph: {i['functions']} functions, {i['callx']} indirect call sites; ours from {i.get('ci_files', 0)} .ci "
               f"files ({i.get('ci_functions', 0)} functions, +{i.get('ci_edges_added', 0)} edges objdump missed); "
               f"app-table edges {i['app_edges']}, transports {i['transport_edges']}, curated {i['curated_edges']}")
    if a.worst.unresolved:
        out.append(f"unresolved indirect calls on the worst path (not charged): {a.worst.unresolved}")
    if i.get("frame_mismatch"):
        out.append(f"note: .ci frame != ELF entry for {len(i['frame_mismatch'])} function(s) (larger used): "
                   f"{i['frame_mismatch'][:3]}")
    return out
