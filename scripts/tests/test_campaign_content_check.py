"""Trigger: tools/campaign_content_check.py, repair_chassis_refs in tools/import_campaign.py."""
import csv
import io
from pathlib import Path
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import campaign_content_check as check  # noqa: E402

AMMO_MG, MG, GAUSS = 205, 105, 204


def components(machine_gun_live):
    rows = [["Component Table"] + ["h"] * 37]
    for i in range(256):
        cells = [str(i), "undefined", "x"] + ["0"] * 40
        rows.append(cells)
    rows[AMMO_MG + 1][1] = "Ammo"
    rows[MG + 1][1] = "BallisticWeapon" if machine_gun_live else "Removed"
    rows[MG + 1][check.AMMO_ID] = str(AMMO_MG)
    out = io.StringIO(newline="")
    csv.writer(out, lineterminator="\r\n").writerows(rows)
    return out.getvalue().encode("latin-1")


def chassis(variants, with_ammo=True):
    rows = [[""] * 8 for _ in range(23 + 97 * variants)]
    for v in range(variants):
        rows[22 + 97 * v][:2] = ["VariantName", f"V{v}"]
        base = 25 + 97 * v
        if with_ammo:
            rows[base] = ["Item0MasterId", "48", "-1", "-1", str(MG), "Machine Gun", "short", "0"]
            rows[base + 1] = ["Item1MasterId", "58", "-1", "-1", str(AMMO_MG), "MG Array Ammo", "NA", "NA"]
    out = io.StringIO(newline="")
    csv.writer(out, lineterminator="\r\n").writerows(rows)
    return out.getvalue().encode("latin-1")


def campaign(tmp_path, refs):
    missions = tmp_path / "out/data/missions"
    missions.mkdir(parents=True)
    body = "".join(f'st CSVFile = "{c}"\r\nul VariantNumber = {n}\r\n' for c, n in refs)
    (missions / "m1.fit").write_bytes(body.encode())
    return tmp_path / "out"


def finder(files):
    return lambda name: files.get(name)


def test_variant_missing_from_stock_is_pulled_from_the_omnitech_base(tmp_path):
    out = campaign(tmp_path, [("vulture", 1)])
    omni = tmp_path / "omni"
    omni.mkdir()
    (omni / "vulture.csv").write_bytes(chassis(2, with_ammo=False))
    result = check.repair_campaign(out, finder({"vulture.csv": chassis(1, with_ammo=False), "compbas.csv": components(True)}), omni)
    assert result["pulled"] == ["vulture"] and result["clamped"] == []
    assert check.has_variant(check.read_rows((out / "data/objects/vulture.csv").read_bytes()), 1)


def test_variant_absent_everywhere_becomes_variant_zero(tmp_path):
    out = campaign(tmp_path, [("rommel", 1), ("rommel", 0)])
    result = check.repair_campaign(out, finder({"rommel.csv": chassis(1, with_ammo=False), "compbas.csv": components(True)}))
    assert result["clamped"] == [("rommel", 1)]
    assert check.mission_refs((out / "data/missions/m1.fit").read_text()) == {("rommel", 0)}


def test_ammo_of_a_retired_weapon_becomes_an_empty_slot_and_a_live_weapon_keeps_it(tmp_path):
    out = campaign(tmp_path, [("assassin", 0)])
    result = check.repair_campaign(out, finder({"assassin.csv": chassis(1), "compbas.csv": components(False)}))
    assert result["ammo"] == [("assassin", 0, AMMO_MG)]
    fixed = check.read_rows((out / "data/objects/assassin.csv").read_bytes())
    assert fixed[26][4] == "255" and fixed[25][4] == str(MG)
    assert check.orphan_ammo(fixed, 0, check.component_table(components(False))) == []
    live = campaign(tmp_path / "live", [("assassin", 0)])
    assert check.repair_campaign(live, finder({"assassin.csv": chassis(1), "compbas.csv": components(True)}))["ammo"] == []
    assert not (live / "data/objects").exists()


def _mods(tmp_path, with_compbas=True, pak=False):
    mods = tmp_path / "mods"
    (mods / "c1/data/missions").mkdir(parents=True)
    (mods / "c1/data/missions/m1.fit").write_bytes(b'st CSVFile = "vulture"\r\nul VariantNumber = 0\r\n')
    (mods / "c1/mod.json").write_text("{}")
    base = tmp_path / "install/data/objects"
    base.mkdir(parents=True)
    (base / "vulture.csv").write_bytes(chassis(1, with_ammo=False))
    if with_compbas and not pak:
        (base / "compbas.csv").write_bytes(components(True))
    if pak:
        import zipfile
        (tmp_path / "install/paks").mkdir()
        with zipfile.ZipFile(tmp_path / "install/paks/stock.mc2pak", "w") as z:
            z.writestr("data/objects/compbas.csv", components(True))
    return mods, base


def test_compbas_is_resolved_through_the_stock_pak(tmp_path):
    mods, base = _mods(tmp_path, pak=True)
    assert check.main([str(mods), "--base", str(base)]) == 0


def test_an_unresolved_compbas_is_a_hard_error(tmp_path):
    mods, base = _mods(tmp_path, with_compbas=False)
    with pytest.raises(SystemExit, match="compbas.csv not found"):
        check.main([str(mods), "--base", str(base)])


def test_an_unknown_mod_or_an_empty_mods_dir_is_a_hard_error(tmp_path):
    mods, base = _mods(tmp_path)
    with pytest.raises(SystemExit, match="unknown --mod nope"):
        check.main([str(mods), "--base", str(base), "--mod", "nope"])
    empty = tmp_path / "empty"
    empty.mkdir()
    with pytest.raises(SystemExit, match="no campaign mods"):
        check.main([str(empty), "--base", str(base)])
