"""Pilot -> portrait manifests: every pilot resolves to an existing individual image file; no atlas-cell reference survives."""
import json
import os
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import pilot_portrait_manifest as ppm  # noqa: E402

def test_stock_mission_one_profiles_use_their_own_portraits():
    manifest = json.loads((ROOT / "data/art/pilots/manifest.json").read_text())["pilots"]
    for mission, roster, image in (("pmwflash", "pmp_flash", "06"), ("pmwlongshot", "pmp_longshot", "11"),
                                   ("pmwhacksaw", "pmp_hacksaw", "08")):
        assert manifest[mission] == manifest[roster] == f"data/art/pilots/{image}.png"

def test_stock_and_fixture_mod_resolve_to_individual_files(capsys, tmp_path):
    # A repo-built fixture mod stands in for the installed mods (the owner install is never read).
    mod = make_mod(tmp_path, ROOT / "data/art/pilots")
    assert ppm.validate(tmp_path, ROOT)
    ppm.write_mod(mod, ROOT / "data/art/pilots")
    problems = ppm.validate(tmp_path, ROOT)
    table = capsys.readouterr().out
    assert "pmp_flash\tstock\tdata/art/pilots/06.png" in table
    assert problems == []
    (mod / "data/art/pilots/demo/30.png").unlink()
    assert any("demo/30.png does not exist" in problem for problem in ppm.validate(tmp_path, ROOT))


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


def test_archived_sheet_resolves_authored_portrait_and_blank_defaults(tmp_path):
    stock = ROOT / "data/art/pilots"
    mod = make_mod(tmp_path, stock)
    sheet = mod / "data/art/sheet.tga"
    content = sheet.read_bytes()
    sheet.unlink()

    manifest, files, _, _ = ppm.build_mod(mod, stock, read_sheet={"data/art/sheet.tga": content}.get)
    portrait = manifest["pilots"]["pmwcustom"]
    assert portrait == "data/art/pilots/demo/30.png"
    assert files[portrait].getpixel((10, 14))[:3] == (200, 30, 30)
    assert manifest["pilots"]["pmwblank"] == ppm.DEFAULT_FILE


def test_deploy_backfills_manifests_only_for_mods_without_one(tmp_path):
    sys.path.insert(0, str(ROOT / "scripts"))
    import deploy_payload
    mod = make_mod(tmp_path, ROOT / "data/art/pilots")
    target = tmp_path / "target"
    (target / "mods").mkdir(parents=True)
    mod.rename(target / "mods/demo")
    done = deploy_payload.backfill_pilot_portraits(ROOT, target)
    manifest = json.loads((target / "mods/demo/data/art/pilots/manifest.demo.json").read_text())["pilots"]
    assert done == ["demo"] and manifest["pmwstock"] == "data/art/pilots/02.png"
    assert manifest["pmwcustom"] == "data/art/pilots/demo/30.png" and (target / "mods/demo" / manifest["pmwcustom"]).is_file()
    before = (target / "mods/demo/data/art/pilots/manifest.demo.json").read_bytes()
    assert deploy_payload.backfill_pilot_portraits(ROOT, target) == []      # a mod that has a manifest is left alone
    assert (target / "mods/demo/data/art/pilots/manifest.demo.json").read_bytes() == before


def make_zero_sheet_mod(mods, name, indexes):
    """A mod with pilot profiles but no portrait sheet at all (and no layout fit)."""
    mod = mods / name
    (mod / "data/missions/warriors").mkdir(parents=True)
    (mod / "mod.json").write_text(json.dumps({"id": name}))
    for stem, index in indexes.items():
        (mod / f"data/missions/warriors/{stem}.fit").write_text(f"FITini\n[General]\nl PictureIndex = {index}\n")
    return mod


def test_zero_sheet_mod_gets_stock_files_for_stock_indexes_and_the_helmet_otherwise(tmp_path):
    sys.path.insert(0, str(ROOT / "scripts"))
    import deploy_payload
    mods = tmp_path / "mods"
    make_zero_sheet_mod(mods, "nosheet", {"pmwstock": 2, "pmwhelmet": 26, "pmwpast": 40})
    deploy_payload.backfill_pilot_portraits(ROOT, tmp_path)
    pilots = json.loads((mods / "nosheet/data/art/pilots/manifest.nosheet.json").read_text())["pilots"]
    assert pilots == {"pmwstock": "data/art/pilots/02.png", "pmwhelmet": ppm.DEFAULT_FILE, "pmwpast": ppm.DEFAULT_FILE}


def test_one_bad_mod_does_not_abort_the_backfill_and_files_are_not_written_through_hardlinks(tmp_path, monkeypatch):
    sys.path.insert(0, str(ROOT / "scripts"))
    import deploy_payload
    mods = tmp_path / "mods"
    make_zero_sheet_mod(mods, "bad", {"pmwa": 2})
    make_zero_sheet_mod(mods, "good", {"pmwa": 2})
    real = ppm.write_mod
    monkeypatch.setattr(ppm, "write_mod", lambda mod, stock, *a: (_ for _ in ()).throw(ValueError("bad sheet")) if mod.name == "bad" else real(mod, stock, *a))
    assert deploy_payload.backfill_pilot_portraits(ROOT, tmp_path) == ["good"]
    assert not list((mods / "bad/data/art/pilots").glob("manifest.*.json")) if (mods / "bad/data/art/pilots").exists() else True
    # A manifest that exists as a hardlink of a shared file keeps its other name untouched: the write replaces, never rewrites in place.
    shared = tmp_path / "shared.json"
    shared.write_text("seed")
    out = mods / "good/data/art/pilots"
    (out / "manifest.good.json").unlink()
    os.link(shared, out / "manifest.good.json")
    ppm.write_mod(mods / "good", ROOT / ppm.PILOTS)
    assert shared.read_text() == "seed" and (out / "manifest.good.json").read_text() != "seed"
