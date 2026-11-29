"""compat_core.py: one shared MC2X/MCO core with stock ids intact, and extras that restore each family's exact bytes."""
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/mco_import"))
import compat_core as cc  # noqa: E402
from build_object2 import RAW, NUL, read_pak, write_pak  # noqa: E402

HEADER = "File Name,Group ID,NameID,Type,FitID,SPECIAL TYPE"


def fit(name, extra=""):
    return f'FITini\r\n[ObjectType]\r\nst Name = "{name}"\r\n{extra}FITEnd\r\n'.encode()


def pack(root, slots, rows, files=None, strings=None):
    (root / "data/objects").mkdir(parents=True)
    (root / "data/art").mkdir(parents=True)
    write_pak(root / "data/objects/object2.pak", [(NUL, b"") if s is None else (RAW, s) for s in slots])
    (root / "data/art/buildings.csv").write_text(HEADER + "\n" + "".join(f"{n},0,{nid},{t},{f},\n" for n, nid, t, f in rows))
    for rel, data in (files or {}).items():
        (root / rel).parent.mkdir(parents=True, exist_ok=True)
        (root / rel).write_bytes(data)
    if strings:
        p = root / "data/defs/text/en_us/s.fit"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text("".join(f'String {{\n    key = "k{i}"\n    text = "{t}"\n    legacyId = {i}\n}}\n' for i, t in strings.items()))
    return root


@pytest.fixture
def packs(tmp_path, monkeypatch):
    monkeypatch.setattr(cc, "STOCK_SLOTS", 3)
    stock = pack(tmp_path / "stock", [None, fit("tree"), fit("boom")], [("Tree", 1, "BUILDING", 1)])
    # MC2X overwrote stock slot 2 with its own unit and reuses id 3 for "fafnir"; MCO puts "atlas2" at 3.
    mc2x = pack(tmp_path / "mc2x", [None, fit("tree"), fit("thunder"), fit("fafnir", "l ExplosionObject = 2\r\n"), fit("archer")],
                [("Tree", 1, "BUILDING", 1), ("Thunder", 500, "MECH", 2), ("Fafnir", 501, "MECH", 3), ("Archer", 502, "MECH", 4)],
                {"data/objects/fafnir.csv": b"DescIndex,501,,x\r\n", "data/objects/archer.csv": b"mc2x archer",
                 "data/tgl/shared.tgl": b"same", "data/tgl/differ.tgl": b"mc2x art", "data/missions/x.abl": b"rules"},
                {500: "Thunder", 501: "Fafnir", 502: "Archer X"})
    mco = pack(tmp_path / "mco", [None, fit("tree"), fit("boom"), fit("atlas2"), None, fit("archer")],
               [("Tree", 1, "BUILDING", 1), ("Atlas2", 500, "MECH", 3), ("Archer", 501, "MECH", 5)],
               {"data/objects/archer.csv": b"mco archer", "data/tgl/shared.tgl": b"same", "data/tgl/differ.tgl": b"mco art"},
               {500: "Atlas II", 501: "Archer"})
    out = tmp_path / "out"
    out.mkdir()
    report = cc.build(mc2x, mco, stock / "data/objects/object2.pak", stock / "data/art/buildings.csv", out)
    return stock, mc2x, mco, out, report


def rows(path):
    return {n: (int(f), cells) for cells, n, _, f in cc.read_rows(path)[1]}


def test_inventory_classifies_shared_files(packs):
    _, mc2x, mco, _, _ = packs
    inv = cc.inventory(cc.index(mc2x), cc.index(mco))
    assert inv["identical"] == 1 and inv["differ_by_class"] == {"art": 1, "rules": 1, "table": 2, "unit": 1}
    assert "data/tgl/differ.tgl" in inv["differ_list"]


def test_core_table_keeps_stock_ids_and_appends_each_familys_units(packs):
    stock, _, _, out, report = packs
    core = out / "compat-core"
    slots = read_pak(core / "data/objects/object2.pak")[1]
    assert slots[:3] == read_pak(stock / "data/objects/object2.pak")[1]
    table = rows(core / "data/art/buildings.csv")
    assert table["tree"][0] == 1
    names = {n: cc.packet_name(slots[table[n][0]]) for n in ("atlas2", "archer", "thunder", "fafnir")}
    assert names == {"atlas2": "atlas2", "archer": "archer", "thunder": "thunder", "fafnir": "fafnir"}
    assert len({table[n][0] for n in names}) == 4 and min(table[n][0] for n in names) >= 3
    # Same unit in both families: MCO's packet and csv win the core.
    assert (core / "data/objects/archer.csv").read_bytes() == b"mco archer"
    # Fafnir's explosion was MC2X's slot 2 (not stock "boom"): it moved with Fafnir, and its name string got a core id.
    fafnir = cc.packet_text(slots[table["fafnir"][0]])
    ref = int(fafnir.split(b"ExplosionObject = ")[1].split(b"\r")[0])
    assert ref >= 3 and cc.packet_name(slots[ref]) == "thunder"
    assert int(table["fafnir"][1][2]) >= cc.STRING_BASE
    csv_id = int((core / "data/objects/fafnir.csv").read_bytes().split(b",")[1])
    strings = (core / "data/defs/text/en_us/x_compat_core_strings.fit").read_bytes().decode()
    assert f'text = "Fafnir"\r\n    legacyId = {csv_id}' in strings
    assert report["dropped_rows"] == []


def test_extras_over_core_reproduce_each_family_exactly(packs):
    _, mc2x, mco, out, _ = packs
    core = out / "compat-core"
    for src, extra in ((mc2x, out / "mc2x-compat"), (mco, out / "mco-compat")):
        for rel, path in cc.index(src).items():
            mounted = extra / rel if (extra / rel).exists() else core / rel
            assert mounted.read_bytes() == path.read_bytes(), rel
        manifest = (extra / "mod.json").read_text()
        assert '"hidden": true' in manifest and '"compat-core"' in manifest
    # The shared identical art lives only in the core; campaign rules only in the extra.
    assert not (out / "mco-compat/data/tgl/shared.tgl").exists() and (core / "data/tgl/shared.tgl").exists()
    assert (out / "mc2x-compat/data/missions/x.abl").exists() and not (core / "data/missions/x.abl").exists()
