"""Report semantics: tie ranks, compbas IDs, shared ammunition and lab totals."""
import pytest

from tools.bv_calibration_report import ranks, spearman, variants, wire
from tools import bv_calibration_report as report


@pytest.mark.parametrize("newline", ["\r", "\r\n", "\n"])
def test_stock_archive_line_endings(tmp_path, monkeypatch, newline):
    (tmp_path / "misc.fst").touch()
    monkeypatch.setattr(report, "fst_entries", lambda _: [
        (0, 0, 0, "data/objects/fixture.csv", False, b"")])
    text = f'Name,Value{newline}"two{newline}lines",1{newline}'
    monkeypatch.setattr(report, "decompress_entry", lambda *args: text.encode("latin-1"))
    assert report.stock_tables(tmp_path) == {
        "fixture": [["Name", "Value"], [f"two{newline}lines", "1"]]}


def test_tie_aware_rank_correlation():
    assert ranks([9, 1, 1, 5]) == [4, 1.5, 1.5, 3]
    assert spearman([(1, 3), (2, 2), (3, 1)]) == pytest.approx(-1)
    assert spearman([(1, 5), (1, 5), (3, 9)]) == pytest.approx(1)
    assert spearman([(1, 2), (1, 3)]) is None
    assert spearman([]) is None


def test_variant_uses_compbas_id_and_lab_heat_terms():
    rows = [[""] * 12 for _ in range(23)]
    rows[0][0] = "BaseChassisInfo"
    rows[2][1] = "Fixture"
    for index, value in {3: 20, 5: 80, 6: 19, 9: 50, 10: 1000}.items():
        rows[index][4] = str(value)
    rows[16] = ["BaseInternalStructure"] + [10] * 8
    rows[22] = ["VariantName", "Fixture Prime"]
    for ordinal in (100, 100, 7, 10, 25, 30, 31):
        rows.append(["Item0MasterId", "9999", "0", "0", str(ordinal)])
    comps = []
    for ordinal, kind, recycle, heat, damage, br, band in (
        (100, "BallisticWeapon", 3, 2.9, 4, 100, "long"),
        (7, "HeatSink", 0, 0, 4, 0, ""),
        (10, "JumpJet", 0, 7, 0, 0, ""),
        (25, "Bulk", 0, 0, 32, 0, ""),
        (30, "ECM", 0, 0, 2, 0, ""),
        (31, "Sensors", 0, 0, 600, 0, ""),
    ):
        c = ["0"] * 23
        for index, value in {0: ordinal, 1: kind, 4: recycle, 5: heat, 7: damage, 8: br, 10: band}.items():
            c[index] = str(value)
        comps.append(c)
    v, = variants({"compbas": comps, "fixture": rows})
    assert v["armor"] == 112
    assert v["structure"] == 80
    assert v["heat"] == 17          # 20 base + 4 sink - 7 jump-jet heat
    assert v["jump"] == 1
    assert v["ecm"] == 2 and v["sensor"] == 600
    assert v["weapons"] == [(4.0, 1, 3.0, "long", 2)] * 2   # heat truncated, as the lab does
    assert v["legacy_cv"] == 250
    assert wire(v) == "112.0 80.0 19.0 1 17.0 0 2 4.0 1 3.0 long 2 4.0 1 3.0 long 2 2.0 600.0"
