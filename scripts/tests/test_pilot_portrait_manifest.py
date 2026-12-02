"""Pilot -> portrait manifests: every pilot resolves to an existing individual image file; no atlas-cell reference survives."""
import json
import sys
from pathlib import Path

import pytest
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import pilot_portrait_manifest as ppm  # noqa: E402

def test_stock_and_fixture_mod_resolve_to_individual_files(capsys, tmp_path):
    # A repo-built fixture mod stands in for the installed mods (the owner install is never read).
    make_mod(tmp_path, ROOT / "data/art/pilots")
    problems = ppm.validate(tmp_path, ROOT)
    table = capsys.readouterr().out
    assert "pmp_flash\tstock\tdata/art/pilots/06.png" in table
    assert problems == []


def test_atlas_cell_references_fail():
    available = {"data/art/pilots/06.png"}
    for bad in ("data/art/mcui_high2.tga", "data/art/pilots/06.png#3", "data/art/pilots/mc2x_low2.png", "data/art/pilots/09.png"):
        assert ppm.check_rows({"pilots": {"x": bad}}, available, "t"), bad
    assert ppm.check_rows({"pilots": {"x": "data/art/pilots/06.png"}}, available, "t") == []


def make_mod(tmp_path, stock):
    """24-column 20x28 sheet: cell 2 equals stock 02, cell 30 is new art, cell 31 blank."""
    mod = tmp_path / "mod"
    (mod / "data/art").mkdir(parents=True)
    (mod / "data/missions/warriors").mkdir(parents=True)
    (mod / "mod.json").write_text(json.dumps({"id": "demo"}))
    (mod / "data/art/mc2x_deploymentteams.fit").write_text('[PilotIcon]\nl Width = 20\nl Height = 28\nst FileName = "sheet"\n')
    sheet = Image.new("RGBA", (512, 512), (0, 0, 0, 255))
    sheet.paste(Image.open(stock / "02.png").convert("RGBA").resize((20, 28), Image.LANCZOS), (40, 0))
    sheet.paste((200, 30, 30, 255), (6 * 20, 28, 7 * 20, 56))
    sheet.save(mod / "data/art/sheet.tga")
    for stem, extra in {"pmwstock": "l PictureIndex = 2", "pmwcustom": "l PictureIndex = 30", "pmwblank": "l PictureIndex = 31",
                        "pmwnone": "", "pmwpast": "l PictureIndex = 9999"}.items():
        (mod / f"data/missions/warriors/{stem}.fit").write_text(f"FITini\n[General]\n{extra}\n")
    return mod


def test_import_slices_individual_portraits(tmp_path):
    ppm.write_mod(make_mod(tmp_path, ROOT / "data/art/pilots"), ROOT / "data/art/pilots")
    mod = tmp_path / "mod"
    manifest = json.loads((mod / "data/art/pilots/manifest.demo.json").read_text())["pilots"]
    assert manifest["pmwstock"] == "data/art/pilots/02.png"
    assert manifest["pmwcustom"] == "data/art/pilots/demo/30.png"
    assert manifest["pmwblank"] == manifest["pmwnone"] == manifest["pmwpast"] == ppm.DEFAULT_FILE
    own = Image.open(mod / manifest["pmwcustom"])
    assert own.size == (20, 28) and own.getpixel((10, 14))[:3] == (200, 30, 30)
    assert sorted(p.name for p in (mod / "data/art/pilots/demo").iterdir()) == ["30.png"]
