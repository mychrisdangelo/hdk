"""tools/stackcheck.py (`tb.py stack`): the static shell-stack estimate. Synthetic disassembly + GCC call-graph
snippets pin down the rules; the last test runs it on the real device build when there is one."""
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import stackcheck as sc  # noqa: E402

DIS = """
40001000 <task>:
40001000:\tentry\ta1, 0x100
40001003:\tcall8\t40002000 <mid>
40001006:\tl32r\ta8, 400d0000 <_stext> (40003000 <far>)
40001009:\tcallx8\ta8
4000100c:\tcall8\t40009000 <__assert_func>
4000100f:\tretw.n

40002000 <mid>:
40002000:\tentry\ta1, 64
40002003:\tl32i.n\ta9, a10, 44
40002005:\tbeqz.n\ta9, 40002010 <mid+0x10>
40002008:\tmov.n\ta10, a2
4000200a:\tcallx8\ta9
4000200d:\tcall8\t40004000 <rec>
40002010:\tretw.n
40002013:\texcw
40002016:\tcallx12\ta0

40003000 <far>:
40003000:\tentry\ta1, 32
40003003:\tretw.n

40004000 <rec>:
40004000:\tentry\ta1, 48
40004003:\tcall8\t40004000 <rec>
40004006:\tretw.n

40009000 <__assert_func>:
40009000:\tentry\ta1, 4000
40009003:\tretw.n
"""


def graph():
    return sc.Graph(sc.parse_disasm(DIS))


def test_frames_direct_calls_and_long_calls():
    f = sc.parse_disasm(DIS)
    assert f[0x40001000].frame == 256 and f[0x40002000].frame == 64
    assert 0x40003000 in f[0x40001000].calls  # l32r literal + callx = a long call, resolved
    assert f[0x40001000].unresolved == 0
    assert f[0x40002000].unresolved == 1 and f[0x40002000].callx_offsets == [44]  # through a struct field
    assert f[0x40002000].callx_sites == 1  # the callx a0 after excw is padding decoded as code: ignored


def test_noreturn_is_not_charged_and_recursion_is_cut_then_bounded():
    g = graph()
    r = g.worst("task")
    assert r.total == 256 + 64 + 48  # assert (4000) ignored; rec counted once (no bound known)
    assert any("rec <- rec" in c for c in g.cycles)
    sc.RECURSION_BOUND["rec"] = 10
    try:
        r = graph().worst("task")
        assert r.total == 256 + 64 + 48 * 10
        assert "recursion x10" in [p for p in r.path if p[0] == "rec"][0][2]
    finally:
        del sc.RECURSION_BOUND["rec"]


def test_struct_field_calls_resolve_through_the_app_tables():
    g = graph()
    g.f[0x40002000].src = "src/core/menu.c"
    g.f[0x40005000] = sc.Func(0x40005000, "lander_render", 900)
    g.by_name["lander_render"] = [0x40005000]
    assert g.apply_tables({44: {0x40005000}, 32: {0x40003000}}) == 1
    assert g.worst("task").total == 256 + 64 + 900
    assert g.f[0x40002000].unresolved == 0


def test_gcc_call_graph_adds_missed_edges_and_matches_statics_by_file():
    ci = sc.parse_ci_text("""graph: { title: "src/core/menu.c"
node: { title: "src/core/menu.c:far" label: "far\\nsrc/core/menu.c:9:13\\n32 bytes (static)" }
node: { title: "deep_rom" label: "deep_rom\\nx.h:1:1" shape : ellipse }
edge: { sourcename: "src/core/menu.c:far" targetname: "deep_rom" label: "src/core/menu.c:10:3" }
edge: { sourcename: "src/core/menu.c:far" targetname: "__indirect_call" label: "src/core/menu.c:11:3" }
}""")
    syms = [sc.Sym("menu.c", 0, 0, 4, True, "menu.c"), sc.Sym("far", 0x40003000, 4, 2, True, "menu.c")]
    g = sc.Graph(sc.parse_disasm(DIS), syms)
    st = g.merge_ci(ci)
    assert st["ci_functions"] == 1 and st["ci_edges_added"] == 1
    far = g.f[0x40003000]
    assert far.src == "src/core/menu.c" and far.unresolved == 1  # GCC saw an indirect call objdump didn't
    r = g.worst("task")
    assert r.total == 256 + 64 + 48 and any(p[0] == "deep_rom" for p in g.worst("far").path)
    assert g.worst("far").total == 32 + sc.ROM_FRAME


def test_su_parser_reads_gcc_and_clang_lines(tmp_path):
    (tmp_path / "a.su").write_text("src/core/router.c:183:6:router_handle\t256\tstatic\n"
                                   "src/core/router.c:55:reply_error\t512\tdynamic,bounded\n")
    su = sc.parse_su([tmp_path / "a.su"])
    assert su["router_handle"][0] == 256 and su["reply_error"] == (512, "dynamic,bounded", "src/core/router.c")


@pytest.mark.skipif(not (ROOT / ".pio/build/tidbyt/firmware.elf").exists(), reason="no device build")
def test_the_real_firmware_fits_its_shell_stack():
    a = sc.analyse(ROOT)
    report = "\n".join(sc.format_report(a, top=5))
    print("\n" + report)
    assert a.worst.entry == "shell_task" and a.worst.path[0][0] == "shell_task"
    assert a.info["ci_functions"] > 100, "no GCC call graphs: is -fcallgraph-info in src/CMakeLists.txt?"
    assert "router_handle" in a.entries and "app_render" in a.entries
    assert a.ok, report
