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


OWNER_MODS = Path("A:/Games/mc2-opengl/mc2-win64-v0.4/mods")


@pytest.mark.skipif(not (OWNER_MODS / "mother-s-clan-f4fe2232").is_dir(), reason="needs the installed mods (read-only copy of art subset)")
def test_installed_mods_without_manifest_get_the_expected_portraits(tmp_path):
    # Read-only: copies only the layout fits, the sheet and the pilot profiles into a scratch target.
    import shutil
    sys.path.insert(0, str(ROOT / "scripts"))
    import deploy_payload
    for name, art in (("mother-s-clan-f4fe2232", ("mc2x_deploymentteams.fit", "mc2x_low2.tga")), ("MC2X-DEE", ("mcl_gn_deploymentteams.fit",))):
        src, dst = OWNER_MODS / name, tmp_path / "mods" / name
        (dst / "data/art").mkdir(parents=True)
        shutil.copy(src / "mod.json", dst / "mod.json")
        for f in art:
            shutil.copy(src / "data/art" / f, dst / "data/art" / f)
        shutil.copytree(src / "data/missions/warriors", dst / "data/missions/warriors", ignore=shutil.ignore_patterns("*.abl", "*.abi", "*.exe"))
    deploy_payload.backfill_pilot_portraits(ROOT, tmp_path)
    clan = json.loads(next((tmp_path / "mods/mother-s-clan-f4fe2232/data/art/pilots").glob("manifest.*.json")).read_text())["pilots"]
    for stem in ("pmwflash", "pmwlongshot", "pmwtwitch", "pmwmarceror"):
        assert clan[stem] != ppm.DEFAULT_FILE and "/" in clan[stem][len(ppm.PILOTS) + 1:], (stem, clan[stem])   # own sliced art, not the helmet
        assert (tmp_path / "mods/mother-s-clan-f4fe2232" / clan[stem]).is_file()
    dee = json.loads(next((tmp_path / "mods/MC2X-DEE/data/art/pilots").glob("manifest.*.json")).read_text())["pilots"]
    assert dee["pmp_claymore"] == "data/art/pilots/02.png" and dee["pmp_bubba"] == ppm.DEFAULT_FILE   # stock index -> stock file; 26 is the helmet/no art
