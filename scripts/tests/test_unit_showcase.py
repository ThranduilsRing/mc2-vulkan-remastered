"""tools/mco_import/unit_showcase.py: resolve compat-pack VTOL/dropship/copter rows and write the UI-command
script that spawns them beside the capture camera and orders them to move (MODDING-07.1). Offline: a synthetic
pack in tmp_path; no game, no owner data.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "mco_import"))
import unit_showcase as us  # noqa: E402

HEADER = "File Name,Group ID,NameID,Type,FitID,SPECIAL TYPE,ALIGNMENT?,CAPTURABLE\n"


def pack(root: Path, rows: str, tgl=("vtol2", "leopard")) -> Path:
    (root / "data" / "art").mkdir(parents=True)
    (root / "data" / "art" / "Buildings.csv").write_text(HEADER + rows, encoding="latin-1")
    (root / "data" / "tgl").mkdir(parents=True)
    for stem in tgl:
        (root / "data" / "tgl" / f"{stem.upper()}.ini").write_text("[Main]\n", encoding="ascii")
    return root


ROWS = ("Leopard,25,34071,MECH,1255,HELICOPTER,1,1\n"
        "VTOL2,25,VTOL,MECH,1337,HELICOPTER,1,1\n"
        "Streetlight3,-1,27012,BUILDING,114,DROPZONE,1,0\n"
        "Atlas,1,30001,MECH,45,,1,1\n")


def test_resolve_reads_fitid_and_class_case_insensitively(tmp_path):
    units = us.resolve(pack(tmp_path / "p", ROWS), ["vtol2", "LEOPARD"])
    assert [(u.name, u.object_number, u.special) for u in units] == [("VTOL2", 1337, "HELICOPTER"), ("Leopard", 1255, "HELICOPTER")]
    assert all(u.appearance for u in units)


def test_resolve_names_every_missing_unit(tmp_path):
    with pytest.raises(us.ShowcaseError, match=r"not in .*Buildings.csv: karnov2, union2"):
        us.resolve(pack(tmp_path / "p", ROWS), ["VTOL2", "Karnov2", "Union2"])


def test_resolve_refuses_a_non_mover_row(tmp_path):
    with pytest.raises(us.ShowcaseError, match="Streetlight3 is a BUILDING row"):
        us.resolve(pack(tmp_path / "p", ROWS), ["Streetlight3"])


def test_missing_appearance_ini_is_reported_not_guessed(tmp_path):
    units = us.resolve(pack(tmp_path / "p", ROWS, tgl=("vtol2",)), ["VTOL2", "Leopard"])
    assert [u.appearance for u in units] == [True, False]
    with pytest.raises(us.ShowcaseError, match="no appearance ini in the pack: Leopard"):
        us.require_appearances(units)


def test_script_spawns_beside_the_anchor_then_orders_one_move(tmp_path):
    units = us.resolve(pack(tmp_path / "p", ROWS), ["VTOL2", "Leopard"])
    lines = us.script(units, anchor=(100.0, -200.0), spacing=80.0, move=(0.0, 400.0), spawn_at=30, move_at=200)
    assert lines == [
        "at +30 spawn 1337/vtol2 100.0 -200.0",
        "at +31 spawn 1255/leopard 180.0 -200.0",
        "at +40 ground 100.0 -200.0",
        "at +41 ground 180.0 -200.0",
        "at +60 list player",
        "at +200 select all",
        "at +201 order move 140.0 200.0 run",
        "at +260 list player",
    ]


def test_anchor_comes_from_the_first_bookmark_pose(tmp_path):
    marks = tmp_path / "b.json"
    marks.write_text(json.dumps({"schema_v": 1, "mission": "mc2_01", "bookmarks": [
        {"name": "a", "pos": [2453.333, -1984.0, 411.2], "rot": 3.25, "proj": 12.0, "alt": 2000.0},
        {"name": "b", "pos": [0.0, 0.0, 0.0], "rot": 0.0, "proj": 25.0, "alt": 2000.0}]}), encoding="utf-8")
    assert us.anchor_from_bookmarks(marks) == (2453.333, -1984.0)


def test_cli_writes_the_script_and_prints_the_capture_line(tmp_path, capsys):
    p = pack(tmp_path / "p", ROWS)
    out = tmp_path / "showcase.txt"
    rc = us.main(["--pack", str(p), "--anchor", "10,20", "--units", "VTOL2,Leopard", "--out", str(out)])
    assert rc == 0
    text = out.read_text(encoding="utf-8")
    assert text.splitlines()[0] == "at +30 spawn 1337/vtol2 10.0 20.0"
    printed = capsys.readouterr().out
    assert "run_frame_sequence.py" in printed and "--commands" in printed and "MC2_ACTIVE_MOD=" + p.name in printed


def test_cli_fails_loud_on_a_missing_unit(tmp_path, capsys):
    p = pack(tmp_path / "p", ROWS)
    rc = us.main(["--pack", str(p), "--anchor", "0,0", "--units", "VTOL2,Overlord", "--out", str(tmp_path / "x.txt")])
    assert rc == 2
    assert "overlord" in capsys.readouterr().err
    assert not (tmp_path / "x.txt").exists()


@pytest.mark.parametrize("target", ["data/art/Buildings.csv", "data/tgl/VTOL2.ini", "data/new/showcase.txt"])
def test_cli_refuses_an_output_inside_the_pack(tmp_path, capsys, target):
    p = pack(tmp_path / "p", ROWS)
    before = (p / "data" / "art" / "Buildings.csv").read_bytes()
    rc = us.main(["--pack", str(p), "--anchor", "0,0", "--units", "VTOL2", "--out", str(p / target)])
    assert rc == 2
    assert "pack" in capsys.readouterr().err
    assert (p / "data" / "art" / "Buildings.csv").read_bytes() == before
    assert (p / "data" / "tgl" / "VTOL2.ini").read_text(encoding="ascii") == "[Main]\n"
    assert not (p / "data" / "new").exists()


def test_cli_refuses_an_output_that_is_the_bookmark_input(tmp_path, capsys):
    p = pack(tmp_path / "p", ROWS)
    marks = tmp_path / "b.json"
    text = json.dumps({"bookmarks": [{"name": "a", "pos": [1.0, 2.0, 3.0]}]})
    marks.write_text(text, encoding="utf-8")
    rc = us.main(["--pack", str(p), "--bookmarks", str(marks), "--units", "VTOL2", "--out", str(marks)])
    assert rc == 2
    assert marks.read_text(encoding="utf-8") == text
