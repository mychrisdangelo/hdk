"""tools/sizecheck.py (`tb.py size`, run by `tb.py build`): the IRAM / internal DRAM / app-slot budgets."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import sizecheck as sz  # noqa: E402

SIZE_A = """firmware.elf  :
section                     size         addr
.iram0.vectors              1027   1074266112
.iram0.text               125223   1074267140
.iram0.text_end                1   1074392363
.iram0.bss                     0   1074392364
.dram0.data                24220   1073470304
.dram0.bss                 57752   1073494528
.ext_ram.bss               89692   1065353216
.flash.rodata             407796   1061159200
.flash.text              1253411   1074593824
Total                    1959122
"""


def test_parse_sums_the_iram_sections_and_splits_dram():
    s = sz.parse_size_a(SIZE_A)
    assert s.iram == 1027 + 125223 + 1
    assert s.dram == 24220 + 57752
    assert s.psram_bss == 89692


def test_todays_build_passes_with_a_warning_free_report():
    s = sz.parse_size_a(SIZE_A)
    s.app_image, s.app_slot = 1812048, 0x3F0000
    r = sz.check(s)
    assert r.ok and not r.warnings
    assert any(line.startswith("IRAM") for line in r.lines)


def test_iram_nearly_full_fails_and_names_the_fix():
    s = sz.parse_size_a(SIZE_A)
    s.iram = sz.IRAM_TOTAL - 1000
    r = sz.check(s)
    assert not r.ok and "IRAM" in r.failures[0]


def test_dram_growth_warns_then_fails():
    s = sz.parse_size_a(SIZE_A)
    s.dram_bss += sz.DRAM_STATIC_MAX[0] - s.dram + 1
    assert sz.check(s).ok and sz.check(s).warnings
    s.dram_bss += sz.DRAM_STATIC_MAX[1]
    assert not sz.check(s).ok


def test_delta_since_the_last_build_is_reported():
    s = sz.parse_size_a(SIZE_A)
    r = sz.check(s, prev={"iram": s.iram - 300, "dram": s.dram, "psram": s.psram_bss})
    assert "+300 B since last build" in r.lines[0]
    assert "(unchanged)" in r.lines[1]


def test_app_slot_comes_from_the_partition_table():
    assert sz.app_slot_size(ROOT / "boards" / "default_8mb.csv") == 0x3F0000
