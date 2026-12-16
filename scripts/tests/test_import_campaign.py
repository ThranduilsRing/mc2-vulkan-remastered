"""Trigger: tools/import_campaign.py, transfer_mc2x_campaign.py, portable deployment entries."""
import importlib.util
import json
from pathlib import Path
import runpy
import sys
import struct
import zipfile

import pytest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("campaign_import", ROOT / "tools/import_campaign.py")
imp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(imp)


def table(path, payload=b"synthetic object", number=12):
    sys.path.insert(0, str(ROOT / "tools/mco_import"))
    from build_object2 import write_pak, RAW, NUL
    path.parent.mkdir(parents=True, exist_ok=True)
    write_pak(str(path), [(NUL, b"")] * number + [(RAW, payload)])


@pytest.fixture
def sample(tmp_path):
    source, deploy = tmp_path / "download", tmp_path / "game"
    deploy.mkdir()
    (deploy / "mc2.exe").touch()
    for name, data in {
        "data/campaign/demo.fit": b'[Campaign]\nst CampaignName = "Synthetic Campaign"\n[Group0Mission0]\nst FileName = "demo01"\n',
        "data/missions/demo01.fit": b'FITini\nObjectNumber = 12',
        "data/missions/demo01.pak": b'synthetic packet fixture',
    }.items():
        p = source / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    (deploy / "mods/mc2x-compat/data").mkdir(parents=True)
    (source / "data/objects").mkdir()
    (source / "data/objects/compbas.csv").write_bytes(b"shared ammo")
    table(deploy / "mods/mc2x-compat/data/objects/object2.pak")
    return source, deploy


def test_campaign_source_files_exclude_programs_and_launchers(tmp_path):
    data = tmp_path / "data"
    data.mkdir()
    for name in ("mission.fit", "ABLT.EXE", "delete_saves.bat", "run.CMD", "setup.com", "test.SCR"):
        (data / name).touch()
    assert imp.source_files(tmp_path) == {"data/mission.fit": data / "mission.fit"}


def test_mc2x_converter_when_package_is_loaded(monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT / "tools"))
    monkeypatch.delitem(sys.modules, "mc2x_import", raising=False)
    import mc2x_import

    assert hasattr(mc2x_import, "__path__")
    assert callable(imp.legacy.mc2x_converter().main)


@pytest.mark.skipif(sys.version_info < (3, 14), reason="the pak tool requires ZIP Zstandard")
def test_pak_import_leaves_the_converter_name_available(monkeypatch):
    monkeypatch.delitem(sys.modules, "mc2x_import", raising=False)
    runpy.run_path(str(ROOT / "tools/mc2pak.py"))
    assert "mc2x_import" not in sys.modules
    assert callable(imp.legacy.mc2x_converter().validate_source)


def test_mc2x_recipe_logistics_tables():
    converter = imp.legacy.mc2x_converter()
    entries = {e["t"]: e for e in converter.load_recipe()["mods"]["mc2x-compat"]}
    for target, source in {"data/art/buildings.csv": "data/art/mc2x_inv.csv",
                           "data/art/mcl_gn_availablemechentry.fit": "data/art/mc2x_availablemechentry.fit",
                           "data/art/mcl_gn_deploymentteams.fit": "data/art/mc2x_deploymentteams.fit",
                           "data/objects/pilots.csv": "data/objects/mc2xpilots.csv",
                           "data/objects/compbas.csv": "data/objects/mc2xcomp.csv"}.items():
        assert entries[target]["s"] == source
    assert "data/objects/emergencyvehicle.csv" in entries
    assert "data/objects/humvee.csv" in entries


def test_mc2x_dll_strings_include_legacy_ids_and_escape(tmp_path, monkeypatch):
    converter = imp.legacy.mc2x_converter()
    import strings
    monkeypatch.setattr(strings, "extract_strings", lambda _: {12: 'A "pilot"\\path\r\nNext', 99: " "})
    assert converter.write_mc2x_strings(str(tmp_path), str(tmp_path)) == 1
    text = (tmp_path / "mods/mc2x-compat" / converter.STRINGS_REL).read_text()
    assert 'key = "cveg.dll.12"' in text
    assert 'text = "A \'pilot\'\\\\path\\nNext"' in text
    assert 'legacyId = 12' in text and 'source = "cveg_dll"' in text
    assert 'cveg.dll.99' not in text
    assert converter.write_mc2x_strings(str(tmp_path), str(tmp_path), "reap3") == 1
    assert (tmp_path / "mods/reap3" / converter.STRINGS_REL).read_text() == text


@pytest.mark.parametrize("source_name,layout,title", [
    ("MC2X-CVE-G", [("campaign", "Test Mission Collection", "metropolitan"),
                     ("main_campaign", "Carver V (MC2X Edition)", "mc2_01")], "Carver V (MC2X Edition)"),
    ("MC2X-REAP3", [("campaign", "Test Mission Collection", "metropolitan"),
                     ("main_campaign", "Test Mission Collection", "metropolitan"),
                     ("reap3_campaign", "REAP3", "reap3m01")], "REAP3"),
    ("MC2-Exodus", [("campaign", "", "mc2_01"), ("exodus", "Exodus", "a_0_1"),
                    ("tutorial", "", "tut_01")], "Exodus"),
    ("MC2-MagicExpansion", [("campaign", "", "mc2_01"), ("tutorial", "", "tut_01")], "Magic Expansion"),
])
def test_primary_campaign_layouts(tmp_path, source_name, layout, title):
    root = tmp_path / source_name
    campaign = root / "data/campaign"
    campaign.mkdir(parents=True)
    for fit, name, mission in layout:
        (campaign / f"{fit}.fit").write_text(
            f'[Campaign]\nst CampaignName = "{name}"\n[Group0Mission0]\nst FileName = "{mission}"\n')
    campaigns = imp.inspect_source(root)[2]
    assert imp.primary_campaign(campaigns, source_name)["name"] == title


def test_reimport_renames_managed_pack_and_updates_receipt(sample):
    import hashlib
    source, deploy = sample
    (source / "data/campaign/campaign.fit").write_text(
        '[Campaign]\nst CampaignName = "Test Mission Collection"\n[Group0Mission0]\nst FileName = "demo01"\n')
    result = imp.import_campaign(source, deploy)
    target = deploy / "mods" / result["mod"]
    campaigns = imp.inspect_source(source)[2]
    suffix = hashlib.sha256(json.dumps(campaigns, sort_keys=True).encode()).hexdigest()[:8]
    previous = target.with_name("test-mission-collection-" + suffix)
    target.rename(previous)
    renamed = imp.import_campaign(source, deploy)["mod"]
    assert not previous.exists()
    metadata = json.loads((deploy / "mods" / renamed / "mod.json").read_text())
    assert metadata["id"] == renamed and metadata["name"] == "Synthetic Campaign"
    assert imp.import_campaign(source, deploy)["mod"] == renamed


def test_mc2x_shared_roster_keeps_authored_player_profile(tmp_path):
    converter = imp.legacy.mc2x_converter()
    root = tmp_path / "mods/mc2x-compat"
    warriors = root / "data/missions/warriors"
    warriors.mkdir(parents=True)
    profiles = warriors.parent / "profiles"
    profiles.mkdir()
    (profiles / "pmwshadow.fit").write_bytes(b"shared Shadow")
    (warriors / "pmwcobra.fit").write_bytes(b"shared Cobra")
    (warriors / "pmp_cobra.fit").write_bytes(b"authored Cobra")
    for _ in range(2):
        assert converter.write_mc2x_roster(str(tmp_path)) == 2
        assert (warriors / "pmp_shadow.fit").read_bytes() == b"shared Shadow"
        assert (warriors / "pmp_cobra.fit").read_bytes() == b"authored Cobra"
        assert (root / "data/objects/pilots.csv").read_text().splitlines() == ["pmp_cobra", "pmp_shadow"]


def test_mc2x_cveg_roster_adds_player_pilots_once(tmp_path):
    converter = imp.legacy.mc2x_converter()
    roster = tmp_path / "mods/mc2x-compat/data/objects/pilots.csv"
    roster.parent.mkdir(parents=True)
    roster.write_text("pmwace\nPMP_EXISTING\n")
    warriors = tmp_path / "mods/cveg/data/missions/warriors"
    warriors.mkdir(parents=True)
    for name in ("pmp_existing.fit", "pmp_new.fit", "pmwace.fit", "pmp_script.abl"):
        (warriors / name).touch()
    profiles = warriors.parent / "profiles"
    profiles.mkdir()
    (profiles / "pmp_new.fit").write_bytes(b"custom pilot")
    (warriors / "pmp_new.fit").unlink()
    for _ in range(2):
        assert converter.write_cveg_roster(str(tmp_path)) == 2
        assert (tmp_path / "mods/cveg/data/objects/pilots.csv").read_text().splitlines() == [
            "pmwace", "PMP_EXISTING", "pmp_new"]
        assert (warriors / "pmp_new.fit").read_bytes() == b"custom pilot"


def test_player_roster_drops_blank_lines_that_end_the_engine_roster_load(tmp_path):
    from transfer_mc2x_campaign import write_player_roster
    root = tmp_path / "poar"
    (root / "data/objects").mkdir(parents=True)
    (root / "data/objects/pilots.csv").write_bytes(b"pmwace\r\n\r\n\r\npmp_cobra\r\n")
    (root / "data/missions/warriors").mkdir(parents=True)
    (root / "data/missions/warriors/pmp_cobra.fit").touch()
    write_player_roster(root, tmp_path / "none.csv")
    assert (root / "data/objects/pilots.csv").read_bytes() == b"pmwace\r\npmp_cobra\r\n"


def test_omnitech_logistics_portrait_icon_and_kitfox_name(tmp_path, sample):
    from PIL import Image
    original, deploy = sample
    (deploy / "mc2.exe").rename(deploy / "mc2")
    assert imp.import_campaign(original, deploy)["status"] == "installed"
    source, out = tmp_path / "source", tmp_path / "mod"
    art = source / "data/art"
    (art / "mechicons").mkdir(parents=True)
    (out / "data/objects").mkdir(parents=True)
    (out / "data/objects/uller.csv").write_text(
        "BaseChassisInfo,\nIdentification,\nMechName,Kitfox\nHouseID,4\nDescIndex,32072\n")
    (art / "mcl_gn_deploymentteams.fit").write_text(
        '[PilotIcon]\nl Width = 33 // authored size\nl Height = 46\nst FileName = "pilots_high"\n')
    portrait = Image.new("RGBA", (512, 512), "red")
    portrait.paste("blue", (13 * 33, 0, 14 * 33, 46))  # PictureIndex 13: the sheet holds 15 cells of 33 px per row
    portrait.save(art / "pilots_high.tga")
    Image.new("RGBA", (40, 48), "green").save(art / "mechicons/Kitfox.tga")
    (out / "data/missions/warriors").mkdir(parents=True)
    (out / "data/missions/warriors/pmwblue.fit").write_text("FITini" + chr(10) + "[General]" + chr(10) + "l PictureIndex = 13" + chr(10))
    imp.import_logistics_art(source, out)   # sheet in the source art, pilots in the imported mod
    manifest = json.loads(next((out / "data/art/pilots").glob("manifest.*.json")).read_text())["pilots"]
    pilot = Image.open(out / manifest["pmwblue"])
    assert pilot.size == (33, 46) and pilot.getpixel((16, 23)) == (0, 0, 255, 255)
    mech = Image.open(out / "data/art/mechicons/uller.png")
    assert mech.size == (40, 48) and mech.getpixel((20, 24)) == (0, 128, 0, 255)
    names = (out / "data/defs/text/en_us/z_mco_mech_names.fit").read_text()
    assert 'legacyId = 32072' in names and 'text = "Kitfox"' in names


@pytest.mark.parametrize("payload", [b"synthetic object", b"different source one", b"different source two"])
def test_pack_retains_source_table_even_identical_to_compat(sample, payload):
    source, deploy = sample
    own = source / "data/objects/object2.pak"
    table(own, payload)
    buildings = source / "data/art/buildings.csv"
    buildings.parent.mkdir()
    buildings.write_bytes(b"excluded logistics")
    result = imp.import_campaign(source, deploy)
    out = deploy / "mods" / result["mod"]
    assert (out / "data/objects/object2.pak").read_bytes() == own.read_bytes()
    assert not (out / "data/art/buildings.csv").exists()
    assert imp.import_campaign(source, deploy)["status"] == "unchanged"


@pytest.mark.parametrize("damage", ["empty", "out_of_range"])
def test_mc2x_coverage_pack_over_compat_all_first_missions(sample, damage):
    source, deploy = sample
    # Second campaign's first mission must also be checked, even with a good compat table.
    (source / "data/campaign/second.fit").write_bytes(
        b'[Group0Mission0]\nst FileName = "second"')
    (source / "data/missions/second.fit").write_bytes(b'ObjectNumber = 13')
    (source / "data/missions/second.pak").write_bytes(b"fixture")
    table(deploy / "mods/mc2x-compat/data/objects/object2.pak", number=13)
    table(source / "data/objects/object2.pak", number=12 if damage == "out_of_range" else 14)
    if damage == "empty":
        from build_object2 import read_pak, write_pak, RAW
        path = source / "data/objects/object2.pak"
        _, slots = read_pak(str(path))
        slots[12] = (RAW, b"synthetic object")
        write_pak(str(path), slots)
    with pytest.raises(ValueError, match="second.fit: unresolved object packets:.*13"):
        imp.import_campaign(source, deploy)
    assert not list((deploy / "mods").glob("synthetic-*"))


def test_direct_import_compat_table_prefers_loose_over_archive(sample, monkeypatch):
    mc2x = imp.legacy.mc2x_converter()
    import transfer_mc2x_campaign as transfer
    source, deploy = sample
    deploy = deploy / "direct"
    loose = source / "data/objects/object2.pak"
    table(loose)
    (source / "misc.fst").touch()
    archived = b"stale archived table"
    monkeypatch.setattr(transfer.fst, "fst_entries", lambda _: [
        (0, 0, len(archived), "data/objects/object2.pak", False, archived)])
    monkeypatch.setattr(transfer.fst, "decompress_entry", lambda *args: args[-1])
    monkeypatch.setattr(mc2x, "validate_source", lambda _: ([], []))
    monkeypatch.setattr(mc2x, "load_recipe", lambda: {"mods": {"mc2x-compat": [
        {"t": "data/objects/object2.pak", "fst": "misc.fst", "s": "data/objects/object2.pak"}]}})
    assert mc2x.main(["--source", str(source), "--deploy", str(deploy), "--force"]) == 0
    assert (deploy / "mods/mc2x-compat/data/objects/object2.pak").read_bytes() == loose.read_bytes()


@pytest.mark.parametrize("existing", [False, True])
def test_missing_table_fails_new_and_unchanged_with_existing_compat(sample, existing):
    source, deploy = sample
    if existing:
        imp.import_campaign(source, deploy)
    (deploy / "mods/mc2x-compat/data/objects/object2.pak").unlink()
    with pytest.raises(ValueError, match="Missing mc2x-compat object table"):
        imp.import_campaign(source, deploy)
    if not existing:
        assert [p.name for p in (deploy / "mods").iterdir()] == ["mc2x-compat"]


def test_full_source_cannot_inherit_shared_table(sample, monkeypatch):
    source, deploy = sample
    (source / "mc2xres.dll").write_bytes(b"synthetic marker")
    monkeypatch.setattr(imp.legacy, "classify", lambda _: {"action": "transfer", "needs_compat": "mc2x-compat"})
    with pytest.raises(ValueError, match="source object table"):
        imp.import_campaign(source, deploy)


def test_legacy_receipt_cannot_hide_missing_own_table(sample):
    source, deploy = sample
    table(source / "data/objects/object2.pak")
    out = deploy / "mods" / imp.import_campaign(source, deploy)["mod"]
    (out / "data/objects/object2.pak").unlink()
    receipt = out / ".campaign-import.json"
    saved = json.loads(receipt.read_text())
    del saved["files"]["data/objects/object2.pak"]
    receipt.write_text(json.dumps(saved))  # Model a receipt from the old table-less converter.
    with pytest.raises(ValueError, match="source object table"):
        imp.import_campaign(source, deploy)


@pytest.mark.parametrize("archive_present", [False, True])
def test_recipe_loose_fallback_and_missing_names(sample, monkeypatch, capsys, archive_present):
    mc2x = imp.legacy.mc2x_converter()
    source, deploy = sample
    imp.shutil.rmtree(deploy / "mods/mc2x-compat")
    table(source / "data/objects/object2.pak")
    if archive_present:
        (source / "misc.fst").write_bytes(struct.pack("<II", 0xFADDECAF, 0))
    entries = [{"t": n, "fst": "misc.fst", "s": n} for n in
               ("data/objects/object2.pak", "data/objects/missing.fit")]
    monkeypatch.setattr(mc2x, "validate_source", lambda _: ([], []))
    monkeypatch.setattr(mc2x, "load_recipe", lambda: {"mods": {"mc2x-compat": entries}})
    assert mc2x.main(["--source", str(source), "--deploy", str(deploy), "--force"]) == 0
    assert (deploy / "mods/mc2x-compat/data/objects/object2.pak").read_bytes() == (
        source / "data/objects/object2.pak").read_bytes()
    (source / "data/objects/object2.pak").unlink()
    assert mc2x.main(["--source", str(source), "--deploy", str(deploy), "--force"]) == 2
    assert "missing recipe file: data/objects/missing.fit" in capsys.readouterr().err


def test_mco_transfer_keeps_generated_table_and_chassis_fallback(sample, monkeypatch):
    source, deploy = sample
    compat = deploy / "mods/mco-compat/data/objects/object2.pak"
    table(compat)
    table(source / "data/objects/object2.pak", b"short original table")
    (source / "data/missions/demo01.fit").write_bytes(b"ObjectNumber = 2091")
    monkeypatch.setattr(imp.legacy, "classify", lambda _: {"action": "transfer", "needs_compat": "mco-compat"})
    result = imp.import_campaign(source, deploy)
    assert not (deploy / "mods" / result["mod"] / "data/objects/object2.pak").exists()


def test_mc2x_credit_backfill(sample):
    source, deploy = sample
    result = imp.import_campaign(source, deploy)
    mods = deploy / "mods"
    pack = mods / result["mod"]
    path = pack / "mod.json"
    receipt = pack / ".campaign-import.json"
    metadata = json.loads(path.read_bytes())
    metadata["author"] = "Legacy credit"
    path.write_text(json.dumps(metadata), encoding="utf-8")
    saved = json.loads(receipt.read_bytes())
    saved["files"]["mod.json"] = imp.hashlib.sha256(path.read_bytes()).hexdigest()
    receipt.write_text(json.dumps(saved), encoding="utf-8")
    other = mods / "mco-compat" / "mod.json"
    other.parent.mkdir()
    other.write_text('{"id":"mco-compat","author":"MCO"}', encoding="utf-8")

    assert list(imp.legacy.manifest.backfill_mc2x_credit(mods)) == [result["mod"]]
    assert json.loads(path.read_bytes())["author"] == "Wolfman, et al"
    assert json.loads(other.read_bytes())["author"] == "MCO"
    assert not list(imp.legacy.manifest.backfill_mc2x_credit(mods))
    assert imp.import_campaign(source, deploy)["status"] == "unchanged"


def test_misspelled_title_corrected_in_manifest_and_fit(sample):
    source, deploy = sample
    fit = source / "data/campaign/demo.fit"
    fit.write_bytes(fit.read_bytes().replace(b"Synthetic Campaign", b"MechWarriror2Mercs"))
    result = imp.import_campaign(source, deploy)
    out = deploy / "mods" / result["mod"]
    assert result["campaigns"][0]["name"] == "MechWarrior 2 Mercenaries"
    assert json.loads((out / "mod.json").read_text())["name"] == "MechWarrior 2 Mercenaries"
    assert b"MechWarrior 2 Mercenaries" in (out / "data/campaign/demo.fit").read_bytes()
    assert imp.spelled("MechWarriror") == "MechWarrior" and imp.spelled("Exodus") == "Exodus"


def test_folder_zip_same_identity_idempotent_and_read_only(sample, tmp_path):
    source, deploy = sample
    before = imp.digest(imp.source_files(source))
    result = imp.import_campaign(source, deploy)
    assert result["campaigns"][0]["first_mission"] == "demo01"
    metadata = json.loads((deploy / "mods" / result["mod"] / "mod.json").read_text())
    assert metadata["type"] == "campaign" and metadata["dependencies"] == ["mc2x-compat"]
    assert metadata["name"] == "Synthetic Campaign"
    assert metadata["description"] and metadata["author"] == "Wolfman, et al" and metadata["credits"]
    archive = tmp_path / "renamed.zip"
    with zipfile.ZipFile(archive, "w") as z:
        for name, p in imp.source_files(source).items():
            z.write(p, "wrapper/" + name)
    assert imp.import_campaign(archive, deploy)["status"] == "unchanged"
    assert imp.digest(imp.source_files(source)) == before
    (deploy / "mods" / result["mod"] / "data/missions/demo01.fit").write_text("edited")
    with pytest.raises(ValueError, match="changed or is incomplete"):
        imp.import_campaign(source, deploy)


@pytest.mark.parametrize("name", ["../outside", "/absolute", "C:/drive", "data/NUL.txt", "data/x:ads", "data/trailing."])
def test_unsafe_zip_rejected(sample, tmp_path, name):
    source, deploy = sample
    archive = tmp_path / "bad.zip"
    with zipfile.ZipFile(archive, "w") as z:
        z.writestr(name, "bad")
    with pytest.raises(ValueError, match="Unsafe"):
        imp.import_campaign(archive, deploy)
    assert not list((deploy / "mods").glob(".campaign-import-*"))


def test_import_existing_raw_mod_folder_without_changing_source(sample):
    source, deploy = sample
    raw = deploy / "mods" / "mcosetup628(1)"
    source.rename(raw)
    before = imp.digest(imp.source_files(raw))
    result = imp.import_campaign(raw, deploy)
    assert result["status"] == "installed"
    assert (deploy / "mods" / result["mod"] / "mod.json").is_file()
    assert imp.digest(imp.source_files(raw)) == before


def test_incomplete_and_wrong_folder(sample):
    source, deploy = sample
    (source / "data/missions/demo01.pak").unlink()
    with pytest.raises(ValueError, match="demo01.pak"):
        imp.import_campaign(source, deploy)
    with pytest.raises(ValueError, match="campaign root"):
        imp.import_campaign(source / "data/missions", deploy)


def test_missing_compat_does_not_install(sample):
    source, deploy = sample
    imp.shutil.rmtree(deploy / "mods/mc2x-compat/data")
    (deploy / "mods/mc2x-compat").rmdir()
    with pytest.raises(ValueError, match="Missing mc2x-compat"):
        imp.import_campaign(source, deploy)
    assert list((deploy / "mods").iterdir()) == []


def test_source_change_same_size_is_not_silently_skipped(sample):
    source, deploy = sample
    imp.import_campaign(source, deploy)
    (source / "data/missions/demo01.fit").write_bytes(b'FITini\nObjectNumber = 13')
    with pytest.raises(ValueError, match="Different version"):
        imp.import_campaign(source, deploy)


def test_duplicate_zip_case_rejected(sample, tmp_path):
    _, deploy = sample
    archive = tmp_path / "duplicates.zip"
    with zipfile.ZipFile(archive, "w") as z:
        z.writestr("data/test", "a")
        z.writestr("DATA/TEST", "b")
    with pytest.raises(ValueError, match="Duplicate"):
        imp.import_campaign(archive, deploy)


def test_fst_detection_and_malformed_input(sample):
    source, _ = sample
    files = imp.source_files(source)
    offset = 8 + 266 * len(files)
    headers, payload = b"", b""
    for name, path in files.items():
        raw = path.read_bytes()
        headers += struct.pack("<IIII250s", offset, len(raw), len(raw), 0, name.encode())
        payload += raw
        offset += len(raw)
    archive = source / "mission.fst"
    archive.write_bytes(struct.pack("<II", 0xFADDECAF, len(files)) + headers + payload)
    for path in files.values():
        path.unlink()
    _, names, campaigns = imp.inspect_source(source)
    assert campaigns[0]["first_mission"] == "demo01" and "data/missions/demo01.pak" in names
    archive.write_bytes(b"bad")
    with pytest.raises(ValueError, match="Invalid FST"):
        imp.inspect_source(source)


def test_zip_saved_beside_game_and_inno_extraction(sample, monkeypatch):
    source, deploy = sample
    archive = deploy / "download.zip"
    with zipfile.ZipFile(archive, "w") as z:
        for name, path in imp.source_files(source).items():
            z.write(path, name)
    report = deploy / "mods/mc2x-compat/mc2x_import_report.json"
    report.write_text(json.dumps({"source_path": str(source.parent / "deleted-scratch"),
                                 "source_fingerprint": imp.legacy.manifest.source_fingerprint(str(source))}))
    assert imp.import_campaign(archive, deploy)["status"] == "installed"
    installer = source.parent / "download.exe"
    installer.write_bytes(b"synthetic installer")
    monkeypatch.setattr(imp.shutil, "which", lambda name: None)
    (deploy / "innoextract.exe").touch()
    def extract(args, **kwargs):
        from types import SimpleNamespace
        assert args[0] == str(deploy / "innoextract.exe")
        imp.shutil.copytree(source, Path(args[3]) / "app")
        return SimpleNamespace(returncode=0)
    monkeypatch.setattr(imp.subprocess, "run", extract)
    assert imp.import_campaign(installer, deploy)["status"] == "unchanged"
    table = deploy / "mods/mc2x-compat/data/objects/compbas.csv"
    for supplied in (archive, installer):
        assert not Path(json.loads(report.read_text())["source_path"]).exists()
        for damage in (None, b"broken"):
            table.unlink() if damage is None else table.write_bytes(damage)
            assert imp.import_campaign(supplied, deploy)["status"] == "unchanged"
            assert table.read_bytes() == b"shared ammo"


def test_data_root_pack_and_missing_dependency_on_repeat(sample):
    source, deploy = sample
    result = imp.import_campaign(source / "data", deploy)
    assert result["status"] == "installed"
    imp.shutil.rmtree(deploy / "mods/mc2x-compat/data")
    with pytest.raises(ValueError, match="Missing mc2x-compat"):
        imp.import_campaign(source, deploy)


@pytest.mark.parametrize("same", [False, True])
def test_loose_override_uses_bytes_and_first_dependency(sample, same):
    source, deploy = sample
    raw = (source / "data/missions/demo01.fit").read_bytes()
    ref = deploy / "mods/mc2x-compat/data/missions/demo01.fit"
    ref.parent.mkdir()
    ref.write_bytes(raw if same else b"different campaign")
    result = imp.import_campaign(source, deploy)
    out = deploy / "mods" / result["mod"] / "data/missions/demo01.fit"
    assert out.exists() != same
    if not same:
        assert out.read_bytes() == raw


def test_fst_delta_preserves_different_bytes(tmp_path, monkeypatch):
    import transfer_mc2x_campaign as transfer
    ref, out = tmp_path / "ref", tmp_path / "out"
    (ref / "missions").mkdir(parents=True)
    (ref / "missions/demo.fit").write_bytes(b"base")
    monkeypatch.setattr(transfer.fst, "fst_entries", lambda _: [(0, 0, 0, "data/missions/demo.fit", False, b"")])
    monkeypatch.setattr(transfer.fst, "decompress_entry", lambda *args: b"override")
    assert transfer.extract_fst("fixture", str(out), refs=[str(ref)]) == 1
    assert (out / "data/missions/demo.fit").read_bytes() == b"override"
    assert not transfer.in_refs("data/missions/demo.fit", [str(ref), str(out / "data")], b"override")
    assert transfer.copy_loose_delta(str(ref), [str(ref)], str(out / "data")) == 1
    assert (out / "data/missions/demo.fit").read_bytes() == b"base"
    monkeypatch.setattr(transfer.fst, "fst_entries", lambda _: [(0, 0, 0, "data/objects/mc2xcomp.csv", False, b"")])
    assert transfer.extract_fst_whitelist("fixture", str(out), transfer.MISC_ROSTER) == 1
    assert (out / "data/objects/compbas.csv").read_bytes() == b"override"


@pytest.mark.parametrize("names", [
    ["compbas.csv"], ["mc2xcomp.csv", "compbas.csv"], ["compbas.csv", "mc2xcomp.csv"]])
def test_campaign_component_table_spellings(tmp_path, monkeypatch, names):
    import transfer_mc2x_campaign as transfer
    entries = [(0, 0, 0, "data/objects/" + name, False, name.encode()) for name in names]
    entries += [(0, 0, 0, "data/objects/VonLuckner.csv", False, b"authored profile"),
                (0, 0, 0, "data/art/gui.csv", False, b"old GUI")]
    monkeypatch.setattr(transfer.fst, "fst_entries", lambda _: entries)
    monkeypatch.setattr(transfer.fst, "decompress_entry", lambda off, comp, real, lz, data: data)
    transfer.extract_fst_whitelist("fixture", str(tmp_path), transfer.campaign_roster(entries))
    expected = b"mc2xcomp.csv" if "mc2xcomp.csv" in names else b"compbas.csv"
    assert (tmp_path / "data/objects/compbas.csv").read_bytes() == expected
    assert (tmp_path / "data/objects/vonluckner.csv").read_bytes() == b"authored profile"
    assert not (tmp_path / "data/art/gui.csv").exists()


@pytest.mark.parametrize("failure", ["rc", "missing"])
def test_failed_transfer_is_never_published(sample, monkeypatch, failure):
    source, deploy = sample
    original = imp.legacy._run_step
    def fail(step, args):
        if failure == "rc":
            return 7
        original(step, args)
        (Path(args[args.index("--out") + 1]) / "data/missions/demo01.pak").unlink()
    monkeypatch.setattr(imp.legacy, "_run_step", fail)
    with pytest.raises(ValueError, match="transfer failed: 7" if failure == "rc" else "demo01.pak.*download"):
        imp.import_campaign(source, deploy)
    assert [p.name for p in (deploy / "mods").iterdir()] == ["mc2x-compat"]


@pytest.mark.parametrize("missing_table", [False, True])
def test_new_compat_keeps_its_component_table(sample, monkeypatch, missing_table):
    import shutil
    source, deploy = sample
    (source / "data/objects/compbas.csv").unlink()
    imp.shutil.rmtree(deploy / "mods/mc2x-compat/data")
    (deploy / "mods/mc2x-compat").rmdir()
    (source / "misc.fst").write_bytes(b"\xaf\xec\xdd\xfa" + bytes(300))
    entries = [(274, 0, 0, "data/objects/mc2xcomp.csv", False, bytes(300))]
    monkeypatch.setattr(imp.legacy.fst, "fst_entries", lambda _: entries)
    monkeypatch.setattr(imp.legacy.fst, "decompress_entry", lambda *args: b"authored ammo")
    monkeypatch.setattr(imp.legacy, "classify", lambda _: {"action": "convert", "needs_compat": "mc2x-compat"})
    monkeypatch.setattr(imp.legacy, "_plan", lambda *args: [{"kind": "build", "targets": ["mc2x-compat"], "args": []}])
    monkeypatch.setattr(imp.legacy, "_subst", lambda args, staged, deploy: [staged])
    def convert(step, args):
        if step["kind"] == "build":
            (Path(args[0]) / "mods/mc2x-compat/data").mkdir(parents=True)
            if not missing_table:
                table(Path(args[0]) / "mods/mc2x-compat/data/objects/object2.pak")
        else:
            destination = Path(args[args.index("--out") + 1])
            shutil.copytree(source / "data", destination / "data")
        return 0
    monkeypatch.setattr(imp.legacy, "_run_step", convert)
    if missing_table:
        with pytest.raises(ValueError, match="Missing mc2x-compat object table"):
            imp.import_campaign(source, deploy)
        assert not list((deploy / "mods").iterdir())
        return
    imp.import_campaign(source, deploy)
    assert (deploy / "mods/mc2x-compat/data/objects/compbas.csv").read_bytes() == b"authored ammo"


def test_omnitech_campaign_eula_selects_mco(sample):
    source, _ = sample
    (source / "MCO EULA campaigns.txt").write_text("MCO campaign license")
    assert imp.legacy.classify(str(source))["needs_compat"] == "mco-compat"


def test_campaign_object_holes_without_loose_objects(tmp_path):
    source, out, ref = tmp_path / "source", tmp_path / "out", tmp_path / "ref"
    (source / "data/art").mkdir(parents=True)
    (source / "data/art/buildings.csv").write_text(
        "name,group,id,type,fitid\nUnavailable,0,0,VEHICLE,2092\n")
    table(ref / "objects/object2.pak")
    imp.fill_campaign_object_slots(source, out, [str(ref)])
    imp.import_logistics_art(source, out)
    assert not out.exists()


def test_campaign_object_holes_use_authored_definitions(tmp_path):
    sys.path.insert(0, str(ROOT / "tools/mco_import"))
    from build_object2 import read_pak, write_pak, RAW, NUL
    source, out, ref = tmp_path / "source", tmp_path / "out", tmp_path / "ref"
    (source / "data/art").mkdir(parents=True)
    (source / "data/objects").mkdir()
    (ref / "objects").mkdir(parents=True)
    slots = [(NUL, b"")] * 2100
    slots[1200] = (RAW, b"shared definition")
    write_pak(str(ref / "objects/object2.pak"), slots)
    (source / "data/art/buildings.csv").write_text(
        "name,group,id,type,fitid\nExisting,0,0,VEHICLE,1200\n"
        "JEdgar(Flamer),0,0,VEHICLE,2091\nUnavailable,0,0,VEHICLE,2092\n")
    definition = b"FITini\n[ObjectClass]\nl ObjectTypeNum = 1\nFITend"
    (source / "data/objects/JEdgar(Flamer).fit").write_bytes(definition)
    (source / "data/objects/Existing.fit").write_bytes(b"campaign override")
    imp.fill_campaign_object_slots(source, out, [str(ref)])
    _, result = read_pak(str(out / "data/objects/object2.pak"))
    assert result[1200] == slots[1200]
    assert result[2091] == (RAW, definition)
    assert result[2092] == (NUL, b"")
    assert read_pak(str(ref / "objects/object2.pak"))[1] == slots


@pytest.mark.skipif(sys.platform != "win32", reason="Windows batch launcher")
def test_batch_preserves_relative_source_and_failure(tmp_path):
    import subprocess
    game = tmp_path / "game with spaces"
    (game / "tools").mkdir(parents=True)
    (tmp_path / "relative.zip").touch()
    (game / "tools/import_campaign.py").write_text(
        "import os, sys\nassert sys.argv[1] == 'relative.zip'\nassert os.path.isfile(sys.argv[1])\nsys.exit(7)\n")
    launcher = game / "import-campaign.bat"
    launcher.write_bytes((ROOT / "scripts" / "launch" / "import-campaign.bat").read_bytes())
    (game / "import-campaign.py").write_bytes((ROOT / "scripts" / "launch" / "import-campaign.py").read_bytes())
    run = subprocess.run(["cmd", "/d", "/c", "call", str(launcher), "relative.zip"], cwd=tmp_path,
                         input="\n", capture_output=True, text=True,
                         **imp.console_child.child_kwargs(redirected=True))
    assert run.returncode == 7, run.stdout + run.stderr


def test_existing_shared_components_repaired_on_unchanged_import(sample, tmp_path, capsys):
    source, deploy = sample
    result = imp.import_campaign(source, deploy)
    dep = deploy / "mods/mc2x-compat"
    # A mission-only pack must repair from the compatibility base's provenance.
    base = tmp_path / "full-base"
    (base / "data/objects").mkdir(parents=True)
    (base / "data/objects/mc2xcomp.csv").write_bytes(b"base ammo")
    (dep / "mc2x_import_report.json").write_text(json.dumps({
        "source_path": str(base), "source_sha256": imp.digest(imp.source_files(base))}))
    table = dep / "data/objects/compbas.csv"
    for corrupt in (None, b"broken"):
        if corrupt is None:
            table.unlink()
        else:
            table.write_bytes(corrupt)
        assert imp.import_campaign(source, deploy)["status"] == "unchanged"
        assert table.read_bytes() == b"base ammo"
        assert "Repaired shared component table" in capsys.readouterr().err
    assert imp.import_campaign(source, deploy)["mod"] == result["mod"]


@pytest.mark.parametrize("names", [["mc2xcomp.csv"], ["compbas.csv", "mc2xcomp.csv"]])
def test_loose_component_alias_and_priority(tmp_path, names):
    import transfer_mc2x_campaign as transfer
    source, out = tmp_path / "source", tmp_path / "out"
    (source / "objects").mkdir(parents=True)
    for name in names:
        (source / "objects" / name).write_bytes(name.encode())
    transfer.copy_loose_delta(str(source), [], str(out))
    assert (out / "objects/compbas.csv").read_bytes() == b"mc2xcomp.csv"
    assert not (out / "objects/mc2xcomp.csv").exists()


@pytest.mark.parametrize("damage", ["missing", "changed", "unverified"])
def test_unavailable_base_requires_verified_source(sample, tmp_path, damage):
    source, deploy = sample
    imp.import_campaign(source, deploy)
    dep = deploy / "mods/mc2x-compat"
    report = dep / "mc2x_import_report.json"
    base = tmp_path / "base"
    imp.shutil.copytree(source, base)
    provenance = {"source_path": str(base), "source_sha256": imp.digest(imp.source_files(base))}
    (base / "data/objects/compbas.csv").write_bytes(b"wrong")
    if damage == "missing":
        imp.shutil.rmtree(base)
    if damage == "unverified":
        provenance.pop("source_sha256")
    report.write_text(json.dumps(provenance))
    (source / "data/objects/compbas.csv").write_bytes(b"other")
    with pytest.raises(ValueError, match="supply the original.*base ZIP, EXE or folder"):
        imp.repair_shared_components(dep, source, tmp_path)
    assert (dep / "data/objects/compbas.csv").read_bytes() == b"shared ammo"


def test_imported_id_resolves_legacy_manifest_without_changing_stock(sample):
    from scripts.run_smoke import _modmission_env_guard
    from scripts.smoke_lib.manifest import Entry
    source, deploy = sample
    mod = imp.import_campaign(source, deploy)["mod"]
    entry = Entry(tier="tier3", stem="demo01", mod="OldFolder", deps="OldBase")
    ok, env, error = _modmission_env_guard(entry, deploy, {"MC2_ACTIVE_MOD": mod})
    assert ok and not error
    assert env == {"MC2_ACTIVE_MOD": mod, "MC2_MOD_DEPS": "mc2x-compat"}
    assert entry.mod == "OldFolder"
    assert _modmission_env_guard(Entry(tier="tier1", stem="mc2_01"), deploy, {}) == (True, {}, "")
    (deploy / "mods" / mod / "mod.json").write_text("{}")
    assert not _modmission_env_guard(entry, deploy, {"MC2_ACTIVE_MOD": mod})[0]


def test_release_install_campaign_stands_in_for_a_missing_catalog_mod(tmp_path):
    """dedup-6: a release install has no import receipts and no dev folder names; the caller's released campaign that
    carries the catalog mission FIT runs it. A present catalog mod, or a caller without that FIT, still loses."""
    from scripts.run_smoke import _modmission_env_guard
    from scripts.smoke_lib.manifest import Entry

    released = tmp_path / "mods/eagle-2-01-ae7328a8"
    (released / "data/missions").mkdir(parents=True)
    (released / "data/missions/cfv2_mission1_escort.fit").write_bytes(b"[Mission]\r\n")
    (released / "mod.json").write_text(json.dumps({"id": released.name, "dependencies": ["mco-compat"]}))
    entry = Entry(tier="tier3", stem="cfv2_mission1_escort", mod="MCO-ClanEagle", deps="mco-compat")
    caller = {"MC2_ACTIVE_MOD": released.name}
    assert _modmission_env_guard(entry, tmp_path, caller) == (
        True, {"MC2_ACTIVE_MOD": released.name, "MC2_MOD_DEPS": "mco-compat"}, "")
    # No caller selection, or a caller mod without the FIT: the missing catalog mod is still an error.
    assert not _modmission_env_guard(entry, tmp_path, {})[0]
    other = Entry(tier="tier3", stem="desfox1", mod="desertfoxformcosetup", deps="mco-compat")
    assert "mod dir not found" in _modmission_env_guard(other, tmp_path, caller)[2]
    # A wrong id in mod.json does not stand in.
    (released / "mod.json").write_text(json.dumps({"id": "someone-else"}))
    assert not _modmission_env_guard(entry, tmp_path, caller)[0]
    # A deploy that has the catalog mod keeps using it (dev installs).
    (released / "mod.json").write_text(json.dumps({"id": released.name, "dependencies": ["mco-compat"]}))
    dev = tmp_path / "mods/MCO-ClanEagle/data/missions"
    dev.mkdir(parents=True)
    (dev / "cfv2_mission1_escort.fit").write_bytes(b"[Mission]\r\n")
    assert _modmission_env_guard(entry, tmp_path, caller)[1]["MC2_ACTIVE_MOD"] == "MCO-ClanEagle"


def test_batch_preserves_callers_relative_source_directory():
    batch = (ROOT / "scripts" / "launch" / "import-campaign.bat").read_text().lower()
    assert "cd /d" not in batch and "pushd" not in batch


def test_auto_detects_base_before_addons_and_skips_managed(sample, monkeypatch):
    source, deploy = sample
    raw = deploy / "mods/z-omnitech"
    source.rename(raw)
    (raw / "art.fst").touch()
    addon = deploy / "mods/a-desertfox"
    imp.shutil.copytree(raw, addon)
    (addon / "art.fst").unlink()
    managed = deploy / "mods/managed"
    imp.shutil.copytree(addon, managed)
    (managed / "mod.json").write_text('{}')
    calls = []
    def convert(path, game):
        calls.append(path.name)
        return {"status": "installed", "mod": path.name + "-converted"}
    monkeypatch.setattr(imp, "import_campaign", convert)
    state = imp.auto_import(deploy)
    assert calls == [raw.name, addon.name]
    assert not state["running"] and "complete" in state["message"]
    assert (raw / "data/campaign/demo.fit").is_file()
    assert not (raw / "mod.json").exists()


@pytest.mark.parametrize("flat", [False, True])
def test_auto_restart_skips_import_and_changed_stamp_reruns(sample, monkeypatch, flat):
    source, deploy = sample
    if flat:
        source = source / "data"
    raw = deploy / "mods/exodus"
    source.rename(raw)
    result = imp.auto_import(deploy)
    target = deploy / "mods" / result["sources"][raw.name]["mod"]
    receipt = (target / ".campaign-import.json").read_bytes()
    calls = []
    monkeypatch.setattr(imp, "import_campaign", lambda *args: calls.append(args) or {"status": "installed", "mod": target.name})
    imp.auto_import(deploy)
    assert not calls
    assert (target / ".campaign-import.json").read_bytes() == receipt
    (raw / ("missions" if flat else "data/missions") / "demo01.fit").write_bytes(b'FITini\nObjectNumber = 13')
    imp.auto_import(deploy)
    assert len(calls) == 1


def test_auto_exact_error_persisted_and_retried(sample, monkeypatch, capsys):
    source, deploy = sample
    raw = deploy / "mods/exodus"
    source.rename(raw)
    calls = []
    def fail(*args):
        calls.append(args)
        print("missing authored object data/objects/example.fit", file=sys.stderr)
        raise SystemExit(7)
    monkeypatch.setattr(imp, "import_campaign", fail)
    state = imp.auto_import(deploy)
    error = state["sources"][raw.name]["error"]
    assert "7" in error and "data/objects/example.fit" in error
    assert json.loads((deploy / "mods/.campaign-auto.json").read_text())["sources"][raw.name]["error"] == error
    assert imp.auto_import(deploy)["sources"][raw.name]["error"] == error
    assert len(calls) == 2


@pytest.mark.parametrize("age", [0, 25 * 3600])
def test_auto_real_converter_retries_after_base_appears_and_reaps_staging(sample, monkeypatch, age):
    source, deploy = sample
    raw = deploy / "mods/exodus"
    source.rename(raw)
    compat = deploy / "mods/mc2x-compat/data"
    imp.shutil.rmtree(compat)
    stale = deploy / "mods/.campaign-import-interrupted/data"
    stale.mkdir(parents=True)
    (stale.parent / ".import-owner.json").write_text(json.dumps({"pid": imp.os.getpid(), "started": imp.time.time() - age}))
    monkeypatch.setattr(imp, "pid_alive", lambda pid: bool(age))
    leftover = stale / "readonly.fit"
    leftover.write_text("interrupted output")
    leftover.chmod(0o400)
    first = imp.auto_import(deploy)["sources"][raw.name]
    assert "Missing mc2x-compat" in first["error"]
    assert not stale.parent.exists()
    compat.mkdir(parents=True)
    table(compat / "objects/object2.pak")
    second = imp.auto_import(deploy)["sources"][raw.name]
    assert first["stamp"] == second["stamp"]
    assert second["status"] == "installed" and "error" not in second
    assert second["import_seconds"] >= 0


def test_auto_preserves_foreign_and_live_staging(sample, monkeypatch):
    _, deploy = sample
    foreign = deploy / "mods/.campaign-import-player"
    foreign.mkdir()
    (foreign / "save.fit").write_text("player data")
    original = imp.inspect_source
    def inspect(root):
        staged = next((deploy / "mods").glob(".campaign-import-*/.import-owner.json"))
        assert json.loads(staged.read_text())["pid"] == imp.os.getpid()
        assert imp.pid_alive(imp.os.getpid())
        imp.auto_import(deploy)
        assert staged.is_file() and (foreign / "save.fit").read_text() == "player data"
        return original(root)
    monkeypatch.setattr(imp, "inspect_source", inspect)
    assert imp.import_campaign(sample[0], deploy)["status"] == "installed"


@pytest.mark.parametrize("reverse", [False, True])
@pytest.mark.parametrize("mode", ["loose", "archive", "both", "identical", "mco"])
def test_fix1_source_table_resolution(sample, monkeypatch, mode, reverse):
    import transfer_mc2x_campaign as transfer
    source, deploy = sample
    loose = source / "data/objects/object2.pak"
    table(loose)
    raw = loose.read_bytes()
    if mode == "archive":
        loose.unlink()
    archives = [source / "z.fst", source / "a.fst"]
    if reverse:
        archives.reverse()
    if mode in ("loose", "identical"):
        archives = []
    for archive in archives:
        archive.touch()
    entries = lambda path: [(0, 0, 0, "data/objects/object2.pak", False,
                            raw if mode == "archive" and Path(path).name == "a.fst" else b"different archived bytes")]
    monkeypatch.setattr(transfer.fst, "fst_entries", entries)
    monkeypatch.setattr(imp, "fst_entries", entries)
    monkeypatch.setattr(transfer.fst, "decompress_entry", lambda *args: args[-1])
    original = Path.glob
    monkeypatch.setattr(Path, "glob", lambda p, pattern: iter(archives) if p == source and pattern == "*.fst" else original(p, pattern))
    ref = deploy / ("mods/mco-compat/data" if mode == "mco" else "mods/mc2x-compat/data")
    out = deploy / "pack"
    monkeypatch.setattr(sys, "argv", ["transfer", "--source", str(source), "--out", str(out), "--refs", str(ref), "--fsts", "--delta-fsts"])
    transfer.main()
    if mode == "mco":
        assert not (out / "data/objects/object2.pak").exists()
    else:
        assert (out / "data/objects/object2.pak").read_bytes() == raw
        imp.validate_mc2x_tables(source, imp.source_files(source), [{"first_mission": "demo01"}], [out, ref.parent, deploy])


@pytest.mark.parametrize("existing", [False, True])
@pytest.mark.parametrize("failure", ["missing", "extract", "provenance", "publish"])
def test_fix1_direct_import_rollback(sample, monkeypatch, existing, failure):
    import hashlib
    mc2x = imp.legacy.mc2x_converter()
    source, deploy = sample
    imp.shutil.rmtree(deploy / "mods")
    mods = deploy / "mods"
    if existing:
        for mod in ("mc2x-compat", "cveg"):
            folder = mods / mod
            folder.mkdir(parents=True)
            (folder / "mc2x_import_report.json").write_text('{"generated_by":"mc2x_import"}')
            (folder / "previous").write_bytes(mod.encode())
        (mods / ".import_reports/old").mkdir(parents=True)
        (mods / ".import_reports/old/report").write_bytes(b"old report")
    snapshot = lambda: {p.relative_to(mods).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest() for p in mods.rglob("*") if p.is_file()}
    before = snapshot()
    table(source / "data/objects/object2.pak")
    entries = [] if failure == "missing" else [{"t": "data/objects/object2.pak", "fst": "loose", "s": "data/objects/object2.pak"}]
    monkeypatch.setattr(mc2x, "validate_source", lambda _: ([], []))
    monkeypatch.setattr(mc2x, "load_recipe", lambda: {"mods": {"mc2x-compat": entries}})
    def fail(*args, **kwargs):
        raise OSError("injected failure")
    if failure == "extract":
        monkeypatch.setattr(mc2x, "extract_mod", fail)
    if failure == "provenance":
        provenance = mc2x._write_provenance
        monkeypatch.setattr(mc2x, "_write_provenance", lambda *a: (provenance(*a), fail()))
    if failure == "publish":
        rename = mc2x.os.rename
        def second(src, dst):
            if Path(src).name == "cveg" and Path(dst) == mods / "cveg":
                fail()
            return rename(src, dst)
        monkeypatch.setattr(mc2x.os, "rename", second)
    try:
        result = mc2x.main(["--source", str(source), "--deploy", str(deploy), "--force"])
    except OSError:
        result = 2
    assert result == 2
    assert snapshot() == before
    assert not list(deploy.glob(".mc2x-import-*"))


@pytest.mark.parametrize("damage", ["symlink", "junction", "dataless"])
def test_fix1_dependency_rejected_before_validation(sample, monkeypatch, damage):
    source, deploy = sample
    imp.import_campaign(source, deploy)
    dep = deploy / "mods/mc2x-compat"
    method = "is_junction" if damage == "junction" else "is_symlink"
    original = getattr(Path, method)
    if damage == "dataless":
        imp.shutil.rmtree(dep / "data")
    else:
        monkeypatch.setattr(Path, method, lambda p: p == dep or original(p))
    read = imp.asset_bytes
    def guarded(layers, name):
        assert dep not in layers, "read linked dependency"
        return read(layers, name)
    monkeypatch.setattr(imp, "asset_bytes", guarded)
    with pytest.raises(ValueError, match="Missing mc2x-compat; import the full compatibility base first"):
        imp.import_campaign(source, deploy)


@pytest.mark.parametrize("kind", ["layer", "directory", "file", "archive", "fallback"])
def test_fix1_asset_rejects_links(tmp_path, monkeypatch, kind):
    layer = tmp_path / "layer"
    path = layer / ("a.fst" if kind == "archive" else "Data/Objects/Object2.PAK")
    path.parent.mkdir(parents=True)
    path.write_bytes(b"target must not be read")
    linked = {"layer": layer, "directory": layer / "Data", "file": path, "archive": path, "fallback": path}[kind]
    original = Path.is_symlink
    monkeypatch.setattr(Path, "is_symlink", lambda p: p == linked or original(p))
    def forbidden(*args):
        pytest.fail("read linked target")
    if kind == "fallback":
        is_file = Path.is_file
        exact = layer / "data/objects/object2.pak"
        monkeypatch.setattr(Path, "is_file", lambda p: False if str(p) == str(exact) else is_file(p))
    monkeypatch.setattr(Path, "read_bytes", forbidden)
    monkeypatch.setattr(imp, "fst_entries", forbidden)
    assert imp.asset_bytes([layer], "data/objects/object2.pak") is None


def test_fix1_case_insensitive_loose_fallback(tmp_path, monkeypatch):
    path = tmp_path / "Data/Objects/Object2.PAK"
    path.parent.mkdir(parents=True)
    path.write_bytes(b"loose wins")
    exact = tmp_path / "data/objects/object2.pak"
    original = Path.is_file
    monkeypatch.setattr(Path, "is_file", lambda p: False if str(p) == str(exact) else original(p))
    (tmp_path / "archive.fst").touch()
    monkeypatch.setattr(imp, "fst_entries", lambda _: pytest.fail("archive read before loose"))
    assert imp.asset_bytes([tmp_path], "data/objects/object2.pak") == b"loose wins"


def test_exodus_mw2mercs_pack_id_stable_across_title_typo_fix(tmp_path):
    # The installed v0.4 pack id exodus-dca4afc8 was hashed from the uncorrected title.
    import hashlib
    root = tmp_path / "root"
    for fit, name, first in (("campaign", "Exodus", "a_0_1"), ("mw2mercs", "MechWarriror2Mercs", "mw2_0_1")):
        p = root / f"data/campaign/{fit}.fit"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(f'[Campaign]\nst CampaignName = "{name}"\n[Group0Mission0]\nst FileName = "{first}"\n'.encode())
    _, _, campaigns = imp.inspect_source(root)
    assert hashlib.sha256(json.dumps(campaigns, sort_keys=True).encode()).hexdigest()[:8] == "dca4afc8"


def test_campaign_family_and_author_metadata(sample):
    source, deploy = sample
    (source / "readme.txt").write_text("Campaign credits\nBy: Example Author\n")
    result = imp.import_campaign(source, deploy)
    metadata = json.loads((deploy / "mods" / result["mod"] / "mod.json").read_text())
    assert metadata["author"] == "Wolfman, et al"
    assert metadata["campaign_group"] == "MC2X"


def test_magic_original_is_an_omnitech_campaign_credited_to_magic(sample, monkeypatch):
    source, deploy = sample
    table(deploy / "mods/mco-compat/data/objects/object2.pak")
    table(source / "data/objects/object2.pak", b"short original table")
    (source / "data/missions/demo01.fit").write_bytes(b"ObjectNumber = 2091")
    for fit in ("campaign", "tutorial"):
        (source / f"data/campaign/{fit}.fit").write_bytes(b'[Campaign]\n[Group0Mission0]\nst FileName = "demo01"\n')
    monkeypatch.setattr(imp.legacy, "classify", lambda _: {"action": "transfer", "needs_compat": "mco-compat"})
    result = imp.import_campaign(source, deploy)
    metadata = json.loads((deploy / "mods" / result["mod"] / "mod.json").read_text())
    assert metadata["campaign_group"] == "MechCommander Omnitech" and metadata["author"] == "Magic"
    assert "tag" not in metadata


def test_hd_texture_rule_drops_only_what_the_layers_below_serve(tmp_path, monkeypatch):
    """rel01 review GLM B1 / Astra 5: an Exodus/Magic HD copy goes only where a lower layer serves the same picture."""
    sys.path.insert(0, str(ROOT / "tools"))
    from assets import pack_assets as pa
    from PIL import Image
    import numpy as np

    for mod in pa.BASE_HD_TEXTURE_MODS:
        for rel in ("data/textures/a.tga", "data/textures/256/a.tga", "data/tgl/x/y.TGA", "data/art/z.tga"):
            assert pa.base_hd_texture_candidate(mod, rel), rel
        for rel in ("data/textures/ex_01.burnin.tga", "data/textures/a.ktx2", "data/missions/ex_01.fit",
                    "data/sound/s.tga"):
            assert not pa.base_hd_texture_candidate(mod, rel)
    assert not pa.base_hd_texture_candidate("carver-v-12345678", "data/textures/a.tga")

    rng = np.random.default_rng(7)
    art = rng.integers(0, 256, (8, 8, 4), np.uint8)
    art[..., 3] = 255
    other = art.copy()
    other[..., :3] = 255 - other[..., :3]

    def save(root, rel, pixels, scale=1):
        target = root / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        Image.fromarray(np.kron(pixels, np.ones((scale, scale, 1), np.uint8))).save(target)
        return target

    compat = tmp_path / "mods/mco-compat"
    compat.mkdir(parents=True)
    exodus, carver = tmp_path / "mods/exodus-fdb13205", tmp_path / "mods/carver-v-12345678"
    save(tmp_path, "data/tgl/128/upscaled.tga", art)
    save(tmp_path, "data/tgl/128/recoloured.tga", art)
    save(compat, "data/art/copied.tga", art)
    dropped = [save(exodus, "data/tgl/128/upscaled.tga", art, 4), save(exodus, "data/art/copied.tga", art),
               save(exodus, "data/textures/mc2_01.normalmap.tga", other)]
    kept = [save(exodus, "data/tgl/128/rommel.tga", art, 4),        # nothing below serves it (unique MCO unit art)
            save(exodus, "data/tgl/128/recoloured.tga", other, 4),  # different art at a key the base serves
            save(exodus, "data/textures/e_4_7.water0001.tga", art),  # per-map water art the base lacks
            save(carver, "data/tgl/128/upscaled.tga", art, 2)]       # the rule is per campaign
    monkeypatch.setattr(pa, "OUR_GENERATED_TGAS", {pa.sha256_file(dropped[2]): "mc2_01.normalmap.tga"})
    manifests = {compat: {}, exodus: {"dependencies": [compat.name]}, carver: {}}
    pa.prune_campaign_copies(tmp_path, manifests)
    assert [p.name for p in dropped if p.exists()] == []
    assert [p.name for p in kept if not p.exists()] == []


def test_same_picture_accepts_rescales_and_rejects_other_art():
    sys.path.insert(0, str(ROOT / "tools"))
    from assets import pack_assets as pa
    import numpy as np

    rng = np.random.default_rng(3)
    art = rng.integers(0, 256, (16, 16, 4), np.uint8)
    art[..., 3] = 255
    big = np.kron(art, np.ones((4, 4, 1), np.uint8))
    assert pa.same_picture(art, art) and pa.same_picture(big, art) and pa.same_picture(art, big)
    noisy = np.clip(big.astype(np.int16) + rng.integers(-6, 7, big.shape), 0, 255).astype(np.uint8)
    noisy[..., 3] = 255
    assert pa.same_picture(noisy, art)                       # an upscaler's re-encode noise
    recolour = art.copy()
    recolour[..., 0] = 255 - recolour[..., 0]
    assert not pa.same_picture(np.kron(recolour, np.ones((4, 4, 1), np.uint8)), art)
    assert not pa.same_picture(art[:, :8], art)              # different aspect
    assert not pa.same_picture(np.kron(art, np.ones((3, 2, 1), np.uint8)), art)  # non-uniform scale


def test_backup_rule_and_referenced_keep(tmp_path):
    sys.path.insert(0, str(ROOT / "tools"))
    from assets import pack_assets as pa
    for rel, rule in (("data/textures/a_backup.tga", "backup-name"), ("MC2XGame.exe.bak", "suffix"),
                      ("app/missions/x.fit.old", "suffix"), ("data/textures/t.tga.orig", "suffix"),
                      ("_preclaude_bak/x.txt", "backup-dir"), ("MC2X_dgVoodoo_Backup/d.dll", "backup-dir"),
                      ("data/campaign/x-backup.abl", "backup-name"),
                      ("data/tgl/thing_old.tgl", None), ("data/textures/a.tga", None)):
        assert pa.backup_rule(rel) == rule, rel
    mod = tmp_path / "m"
    for rel, body in (("data/a_backup.tga", b"12345"), ("data/keep.fit.bak", b"1"), ("data/x.fit", b"file keep.fit.bak"),
                      ("data/tgl/q_old.tgl", b"q"), ("_preclaude_bak/z.txt", b"zz")):
        f = mod / rel
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(body)
    rules = {}
    assert pa.prune_backups(mod, rules) == 2
    assert rules == {"backup-name": 5, "backup-dir": 2}
    assert (mod / "data/keep.fit.bak").exists() and (mod / "data/tgl/q_old.tgl").exists()
    assert not (mod / "_preclaude_bak").exists()


def test_release_runtime_cache_rules(tmp_path):
    """Owner 12-04: .txm tile cache and CPU-water *.water*.tga never ship; other textures do."""
    sys.path.insert(0, str(ROOT / "tools"))
    from assets import pack_assets as pa
    for rel, rule in (("data/textures/00000001.00000002.r64.m1.abc.txm", "txm-cache"),
                      ("data/textures/a_0_5.water.tga", "cpu-water-tga"),
                      ("data/textures/a_0_5.water0003.tga", "cpu-water-tga"),
                      ("data/textures/64/water_ocean.tga", None), ("data/textures/waterfall.tga", None),
                      ("data/textures/a.burnin.tga", None), ("data/art/x.water.tga", None)):
        assert pa.runtime_cache_rule(rel) == rule, rel
    for rel in ("data/textures/c.txm", "data/textures/m.water.tga", "data/textures/m.water0000.tga",
                "data/textures/keep.tga", "data/textures/64/water_ocean.tga"):
        f = tmp_path / rel
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(b"1234")
    totals = pa.prune_runtime_cache(tmp_path)
    assert totals == {"txm-cache": [1, 4], "cpu-water-tga": [2, 8]}
    left = sorted(p.relative_to(tmp_path).as_posix() for p in tmp_path.rglob("*") if p.is_file())
    assert left == ["data/textures/64/water_ocean.tga", "data/textures/keep.tga"]


def test_release_campaign_content_dedupe(tmp_path):
    from assets import pack_assets as pa
    from PIL import Image

    def texture(root, rel, image, **options):
        target = root / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        image.save(target, **options)
        return target

    mod = tmp_path / "mods/campaign"
    compat = tmp_path / "mods/mc2x-compat"
    stock = Image.new("RGB", (128, 128), (120, 75, 30))
    enlarged = stock.resize((512, 512))
    texture(tmp_path, "data/tgl/128/stock.tga", stock)
    texture(tmp_path, "data/tgl/128/custom.tga", stock)
    texture(tmp_path, "data/textures/reencoded.tga", Image.new("RGB", stock.size, "blue"))
    texture(compat, "data/textures/reencoded.tga", stock)
    removed = [
        texture(mod, "data/tgl/root.tga", stock),
        texture(mod, "data/tgl/128/stock.tga", enlarged),
        texture(mod, "data/textures/reencoded.tga", stock, compression="tga_rle"),
    ]
    kept = [
        texture(mod, "data/tgl/128/custom.tga", Image.new("RGB", enlarged.size, "red")),
        texture(mod, "data/textures/unique.burnin.tga", enlarged),
    ]
    for rel, group in [("data/textures/cache.r32", removed),
                       ("data/missions/demo.beauty/visual_height_4x.r32", kept)]:
        path = mod / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"height")
        group.append(path)
    pa.prune_campaign_copies(tmp_path, {mod: {"dependencies": [compat.name]}, compat: {}})
    assert all(not path.exists() for path in removed)
    assert all(path.is_file() for path in kept)


def test_release_burnins_require_generated_provenance_and_raw_stock_jpg(tmp_path):
    sys.path.insert(0, str(ROOT / "tools"))
    from assets import pack_assets as pa
    from PIL import Image

    overlay = tmp_path / "burnin_4x"
    overlay.mkdir()
    stock = Image.new("RGB", (8, 8), "green")
    custom = Image.new("RGB", (8, 8), "red")
    base = tmp_path / "data/textures"
    base.mkdir(parents=True)
    for name in ("identical", "different", "no-base", "packed-png", "campaign-jpg", "truncated"):
        stock.save(overlay / f"{name}.burnin.tga")
    for name in ("identical", "different", "campaign-jpg"):
        stock.save(base / f"{name}.burnin.jpg")
    stock.save(base / "packed-png.burnin.jpg", format="PNG")
    # Astra 11: starts FF D8 FF but does not decode, so the loader falls back to the campaign TGA.
    whole = (base / "identical.burnin.jpg").read_bytes()
    (base / "truncated.burnin.jpg").write_bytes(whole[:len(whole) // 2])
    family = tmp_path / "mods/mco-compat"
    manifests = {family: {}}
    for name in ("exodus", "magic"):
        mod = tmp_path / "mods" / name
        manifests[mod] = {"dependencies": [family.name]}
        textures = mod / "data/textures"
        textures.mkdir(parents=True)
        for stem in ("identical", "no-base", "packed-png", "campaign-jpg", "truncated"):
            stock.save(textures / f"{stem}.burnin.tga")
        custom.save(textures / "campaign-jpg.burnin.jpg")
        custom.save(textures / "different.burnin.tga")
    pa.prune_campaign_copies(tmp_path, manifests, burnin_overlay=overlay)
    for mod in manifests.keys() - {family}:
        # The game probes <map>.burnin.jpg first: base's raw JPEG shadows "different", the campaign's own JPEG
        # shadows "campaign-jpg", and "packed-png" decodes to the same pixels once the campaign TGA is gone.
        for stem in ("identical", "different", "packed-png", "campaign-jpg"):
            assert not (mod / f"data/textures/{stem}.burnin.tga").exists()
        assert (mod / "data/textures/no-base.burnin.tga").is_file()
        assert (mod / "data/textures/campaign-jpg.burnin.jpg").is_file()
        assert pa.usable_burnin_jpeg((base / "identical.burnin.jpg").read_bytes())
        assert not pa.usable_burnin_jpeg((base / "truncated.burnin.jpg").read_bytes())
    # The two campaigns' truncated twins move to the family layer as one copy; the TGA itself is never dropped.
    assert (family / "data/textures/truncated.burnin.tga").is_file() or all(
        (mod / "data/textures/truncated.burnin.tga").is_file() for mod in manifests.keys() - {family})
    assert not (family / "data/textures/different.burnin.tga").exists()


def test_release_colormaps_keep_only_what_the_game_reads_and_stock_lacks(tmp_path):
    from assets import pack_assets as pa
    from PIL import Image

    green, red, blue = (Image.new("RGB", (8, 8), c) for c in ("green", "red", "blue"))

    def save(root, rel, image, **options):
        target = root / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        image.save(target, **options)
        return target

    compat, a, b = (tmp_path / "mods" / name for name in ("mc2x-compat", "a", "b"))
    save(tmp_path, "data/textures/stock.burnin.jpg", green)
    save(tmp_path, "data/textures/stock2.burnin.tga", green)
    save(tmp_path, "data/textures/art.burnin.jpg", green)
    save(tmp_path, "data/textures/cls.tga", red)
    save(tmp_path, "data/textures/mat0_normal.tga", blue)
    save(tmp_path, "data/textures/mat1_normal.tga", blue)
    (tmp_path / "data/objects").mkdir(parents=True)
    (tmp_path / "data/objects/same.csv").write_bytes(b"a,b\r\n")
    (tmp_path / "data/objects/other.csv").write_bytes(b"a,b\r\n")
    save(compat, "data/textures/shared.burnin.jpg", red)
    gone = [
        save(a, "data/textures/stock.tga", green),                       # shadowed by base's JPEG
        save(a, "data/textures/art.burnin.tga", red),                    # shadowed by the campaign's JPEG
        save(a, "data/textures/art.tga", red),
        save(a, "data/textures/newmap.tga", blue),                       # shadowed by its burn-in TGA
        save(a, "data/textures/odd.burnin.jpg", Image.new("RGB", (8, 16), "red")),  # non-square: TGA fallback
        save(a, "data/textures/stock2.burnin.tga", green, compression="tga_rle"),   # base pixels, other bytes
        save(a, "data/textures/mat0_normal.tga", blue, compression="tga_rle"),
    ]
    copy = a / "data/textures/stock.burnin.jpg"
    copy.write_bytes((tmp_path / "data/textures/stock.burnin.jpg").read_bytes())
    twin = a / "data/textures/shared.burnin.jpg"
    twin.write_bytes((compat / "data/textures/shared.burnin.jpg").read_bytes())
    (a / "data/objects").mkdir(parents=True)
    (a / "data/objects/same.csv").write_bytes(b"a,b\n")
    (a / "data/objects/other.csv").write_bytes(b"a,c\n")
    gone += [copy, twin, a / "data/objects/same.csv"]
    kept = [
        save(a, "data/textures/art.burnin.jpg", red),                    # the author's art for a stock map name
        save(a, "data/textures/newmap.burnin.tga", red),
        save(a, "data/textures/plain.tga", red),
        save(a, "data/textures/odd.burnin.tga", red),
        save(a, "data/textures/cls.burnin.tga", red),                    # stock's plain TGA is burned at load
        save(a, "data/textures/mat1_normal.tga", red),
        a / "data/objects/other.csv",
    ]
    manifests = {compat: {}, a: {"dependencies": [compat.name]}, b: {"dependencies": [compat.name]}}
    pa.prune_campaign_copies(tmp_path, manifests)
    assert [p for p in gone if p.exists()] == []
    assert [p for p in kept if not p.exists()] == []
    assert (compat / "data/textures/shared.burnin.jpg").is_file()


def test_release_unplayed_mission_twins_move_to_family_layer(tmp_path):
    from assets import pack_assets as pa

    compat = tmp_path / "mods/mc2x-compat"
    (compat / "data").mkdir(parents=True)
    manifests, fits = {compat: {}}, {}
    for name in ("a", "b", "c"):
        mod = tmp_path / "mods" / name
        manifests[mod] = {"type": "campaign", "dependencies": [compat.name]}
        fit = mod / "data/campaign/main.fit"
        fit.parent.mkdir(parents=True)
        fit.write_bytes(b'[Group0Mission0]\r\nst FileName = "played"\r\n' if name == "a" else b"[Campaign]\r\n")
        fits[fit] = fit.read_bytes()
        if name == "c":
            continue
        for rel in ("data/missions/demo.pak", "data/missions/demo.fit", "data/textures/demo.burnin.tga",
                    "data/missions/played.pak", "data/missions/played.fit"):
            (mod / rel).parent.mkdir(parents=True, exist_ok=True)
            (mod / rel).write_bytes(rel.encode())
    # Two dependency layers under the same family: their FIT twins are no Solo Missions entry, so they still move.
    for name in ("d", "e"):
        mod = tmp_path / "mods" / name
        manifests[mod] = {"type": "dependency", "dependencies": [compat.name]}
        (mod / "data/missions").mkdir(parents=True)
        (mod / "data/missions/side.fit").write_bytes(b"side mission")
    pa.prune_campaign_copies(tmp_path, manifests, campaign_fits=fits)
    for rel in ("data/missions/demo.pak", "data/textures/demo.burnin.tga"):
        assert (compat / rel).is_file() and not (tmp_path / "mods/a" / rel).exists()
    # The Solo Missions list scans each campaign's own data/missions/*.fit: a campaign keeps every mission FIT it ships.
    for name in ("a", "b"):
        assert (tmp_path / "mods" / name / "data/missions/demo.fit").is_file()
    assert not (compat / "data/missions/demo.fit").exists()
    assert (compat / "data/missions/side.fit").is_file()
    assert not (tmp_path / "mods/d/data/missions/side.fit").exists()
    # dedup-6: a played mission's terrain pak hoists too (VFS-read); its FIT stays for the native solo-mission scan.
    for name in ("a", "b"):
        assert (tmp_path / "mods" / name / "data/missions/played.fit").is_file()
        assert not (tmp_path / "mods" / name / "data/missions/played.pak").exists()
    assert (compat / "data/missions/played.pak").is_file()
    assert not (compat / "data/missions/played.fit").exists()


def _family_stage(tmp_path, names, fit_body):
    compat = tmp_path / "mods/mc2x-compat"
    (compat / "data").mkdir(parents=True)
    manifests, fits = {compat: {}}, {}
    for name in names:
        mod = tmp_path / "mods" / name
        manifests[mod] = {"dependencies": [compat.name]}
        fit = mod / "data/campaign/main.fit"
        fit.parent.mkdir(parents=True)
        fit.write_bytes(fit_body)
        fits[fit] = fit.read_bytes()
    return compat, manifests, fits


def test_release_reap_family_layer_takes_played_mission_twins(tmp_path):
    from assets import pack_assets as pa

    names = ("reap2-d77739be", "reap3-edca8b4d", "reap-pmc-projects-212d8159", "uprise-d4358f96")
    compat, manifests, fits = _family_stage(tmp_path, names, b'[Group0Mission0]\r\nst FileName = "corona"\r\n')
    pmc = tmp_path / "mods" / names[2] / "data/campaign/main.fit"
    pmc.write_bytes(b"[Campaign]\r\n")
    fits[pmc] = pmc.read_bytes()
    for name in names[:2]:
        mod = tmp_path / "mods" / name
        for rel in ("data/missions/corona.pak", "data/missions/corona.fit", "data/missions/corona.beauty/visual_height_4x.r32",
                    "data/missions/corona.beauty/visual_height_mips.r32"):
            (mod / rel).parent.mkdir(parents=True, exist_ok=True)
            (mod / rel).write_bytes(rel.encode())
    # A bake preview no loader reads is dropped first, so it never splits the .beauty unit.
    preview = tmp_path / "mods" / names[0] / "data/missions/corona.beauty/visual_height_preview.png"
    preview.write_bytes(b"preview")
    pa.add_family_layers(tmp_path / "mods", manifests)
    family = tmp_path / "mods/reap-compat"
    assert manifests[family]["hidden"] and manifests[family]["dependencies"] == ["mc2x-compat"]
    for name in names[:3]:
        assert manifests[tmp_path / "mods" / name]["dependencies"] == ["reap-compat", "mc2x-compat"]
    assert manifests[tmp_path / "mods" / names[3]]["dependencies"] == ["mc2x-compat"]
    pa.prune_campaign_copies(tmp_path, manifests, campaign_fits=fits)
    # reap-pmc lacks the map and never plays it; uprise is not a consumer of reap-compat.
    for rel in ("data/missions/corona.pak", "data/missions/corona.beauty/visual_height_4x.r32",
                "data/missions/corona.beauty/visual_height_mips.r32"):
        assert (family / rel).is_file() and not (compat / rel).exists()
        assert not (tmp_path / "mods" / names[0] / rel).exists()
    assert (tmp_path / "mods" / names[0] / "data/missions/corona.fit").is_file()
    assert not preview.exists() and not (family / "data/missions/corona.beauty/visual_height_preview.png").exists()


def test_release_played_mission_hoist_keeps_units_and_consumers(tmp_path):
    from assets import pack_assets as pa

    compat, manifests, fits = _family_stage(tmp_path, ("a", "b", "c"), b'[Group0Mission0]\r\nst FileName = "m1"\r\n')
    for name in ("a", "b"):
        mod = tmp_path / "mods" / name
        for rel in ("data/missions/m1.pak", "data/missions/m1.fit", "data/missions/m1.beauty/visual_height_4x.r32",
                    "data/missions/m1.beauty/visual_damp.r32"):
            (mod / rel).parent.mkdir(parents=True, exist_ok=True)
            (mod / rel).write_bytes(rel.encode() + (name.encode() if rel.endswith("damp.r32") else b""))
    # c's campaign never plays m1, but c lists its own m1 mission FIT (solo missions) without a pak: a hoisted pak would
    # change what that FIT opens.
    cfit = tmp_path / "mods/c/data/campaign/main.fit"
    cfit.write_bytes(b"[Campaign]\r\n")
    fits[cfit] = cfit.read_bytes()
    (tmp_path / "mods/c/data/missions").mkdir(parents=True)
    (tmp_path / "mods/c/data/missions/m1.fit").write_bytes(b"c")
    pa.prune_campaign_copies(tmp_path, manifests, campaign_fits=fits)
    for name in ("a", "b"):
        mod = tmp_path / "mods" / name
        # One sibling differs, so the whole .beauty dir stays; the pak stays because c has the map.
        assert (mod / "data/missions/m1.beauty/visual_height_4x.r32").is_file()
        assert (mod / "data/missions/m1.pak").is_file()
    assert not (compat / "data/missions").exists()


def test_release_shared_colormap_never_outranks_a_consumers_own_colormap(tmp_path):
    from PIL import Image
    from assets import pack_assets as pa

    compat, manifests, fits = _family_stage(tmp_path, ("a", "b", "c", "d"), b"[Campaign]\r\n")
    for name in ("a", "b"):
        jpg = tmp_path / "mods" / name / "data/textures/corona.burnin.jpg"
        jpg.parent.mkdir(parents=True)
        Image.new("RGB", (8, 8), (9, 9, 9)).save(jpg, "JPEG")
    own = tmp_path / "mods/c/data/textures/corona.burnin.tga"
    own.parent.mkdir(parents=True)
    Image.new("RGBA", (8, 8), (200, 1, 1, 255)).save(own)
    pa.prune_campaign_copies(tmp_path, manifests, campaign_fits=fits)
    # c reads its own burn-in TGA; a hoisted JPEG would win the probe order for c.
    assert own.is_file() and not (compat / "data/textures/corona.burnin.jpg").exists()
    assert (tmp_path / "mods/a/data/textures/corona.burnin.jpg").is_file()


def test_release_prune_twice_changes_nothing(tmp_path):
    """dedup-6 review: a second prune of a pruned stage keeps movie_pack and moves nothing (the first pass left an
    unplayed mission script a core share had emptied from mco-compat, and forgot which mods need the movie ZIP)."""
    sys.path.insert(0, str(ROOT / "tools"))
    from assets import pack_assets as pa

    overlay = tmp_path / "base-movies"
    overlay.mkdir()
    (overlay / "intro.bik").write_bytes(b"stock movie")
    mods = tmp_path / "mods"
    core, mc2x, mco = mods / "compat-core", mods / "mc2x-compat", mods / "mco-compat"
    manifests, fits = {core: {}, mc2x: {"dependencies": [core.name]}, mco: {"dependencies": [core.name]}}, {}
    for layer in (core, mc2x, mco):
        (layer / "data").mkdir(parents=True)
    for layer in (mc2x, mco):
        (layer / "data/missions").mkdir()
        (layer / "data/missions/miscfunc.abx").write_bytes(b"shared script")
    for name in ("exodus", "magic"):
        mod = mods / name
        manifests[mod] = {"type": "campaign", "dependencies": [mco.name]}
        fit = mod / "data/campaign/main.fit"
        fit.parent.mkdir(parents=True)
        fit.write_bytes(b'[Group0Mission0]\r\nst FileName = "m01"\r\n')
        fits[fit] = fit.read_bytes()
        (mod / "data/missions").mkdir()
        (mod / "data/missions/miscfunc.abx").write_bytes(b"shared script")
        (mod / "data/movies").mkdir()
        (mod / "data/movies/intro.bik").write_bytes(b"stock movie")

    def state():
        return {rel: path.read_bytes() for path, rel in pa.walk(mods) if not rel.endswith(".release-prune.json")}

    first = pa.prune_campaign_copies(tmp_path, manifests, movie_overlay=overlay, campaign_fits=fits)
    after_first = state()
    assert first["movie_pack"] == ["exodus", "magic"]
    # The first pass already reaches the fixed point: one copy of the script, served by compat-core.
    assert [rel for rel in after_first if rel.endswith("miscfunc.abx")] == ["compat-core/data/missions/miscfunc.abx"]
    second = pa.prune_campaign_copies(tmp_path, manifests, movie_overlay=overlay, campaign_fits=fits)
    assert second == first
    assert state() == after_first


def test_release_movies_match_shipped_native_files(tmp_path):
    sys.path.insert(0, str(ROOT / "tools"))
    sys.path.insert(0, str(ROOT / "scripts"))
    from assets import pack_assets as pa
    import test_release_zip_install as install

    overlay = tmp_path / "base-movies"
    overlay.mkdir()
    (overlay / "COMMON.BIK").write_bytes(b"stock movie")
    (overlay / "override.bik").write_bytes(b"stock movie")
    family = tmp_path / "mods/mco-compat"
    quiet = tmp_path / "mods/quiet"
    (quiet / "data").mkdir(parents=True)
    manifests = {family: {}, quiet: {}}
    for name in ("exodus", "magic"):
        mod = tmp_path / "mods" / name
        manifests[mod] = {"dependencies": [family.name]}
        movies = mod / "data/movies"
        movies.mkdir(parents=True)
        (movies / "common.bik").write_bytes(b"stock movie")
        (movies / "override.bik").write_bytes(b"campaign movie")
    result = pa.prune_campaign_copies(tmp_path, manifests, movie_overlay=overlay)
    for mod in manifests.keys() - {family, quiet}:
        assert not (mod / "data/movies/common.bik").exists()
        assert (mod / "data/movies/override.bik").is_file()
    # The movies ship in the base parts now, so the campaigns that read them need no extra download.
    assert result["movie_pack"] == ["exodus", "magic"]


def test_release_case_variants_with_different_bytes_stop_the_cut(tmp_path):
    """rel01 review Astra 10: one folded name, two payloads -> refuse instead of keeping an arbitrary one."""
    sys.path.insert(0, str(ROOT / "tools"))
    from assets import pack_assets as pa

    a, b = tmp_path / "A", tmp_path / "B"
    a.mkdir(), b.mkdir()
    (a / "COMMON.BIK").write_bytes(b"one")
    (b / "common.bik").write_bytes(b"one")
    assert list(pa.casefold_index([(a / "COMMON.BIK", "data/movies/COMMON.BIK"),
                                   (b / "common.bik", "data/movies/common.bik")], "t")) == ["data/movies/common.bik"]
    (b / "common.bik").write_bytes(b"two")
    with pytest.raises(ValueError, match="differ only in case"):
        pa.casefold_index([(a / "COMMON.BIK", "data/movies/COMMON.BIK"),
                           (b / "common.bik", "data/movies/common.bik")], "t")


def test_release_compat_core_promotion_and_override(tmp_path):
    from assets import pack_assets as pa

    stock = tmp_path
    core, mc2x, mco = (tmp_path / "mods" / name
                       for name in ("compat-core", "mc2x-compat", "mco-compat"))
    campaigns = [tmp_path / "mods" / name for name in ("campaign-a", "campaign-b", "campaign-c")]

    def write(layer, name, data):
        path = layer / "data" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    write(stock, "objects/override.fit", b"stock")
    write(core, "objects/override.fit", b"core")
    override = write(mc2x, "objects/override.fit", b"stock")
    for mod in campaigns[:2]:
        write(mod, "sound/common.wav", b"shared sound")
        write(mod, "textures/family.tga", b"shared texture")
        write(mod, "textures/missing.tga", b"absent from campaign-c")
        write(mod, "missions/terrain.pak", b"shared terrain")
        write(mod, "missions/scout.pak", b"mission archive")
        write(mod, "missions/scout.fit", b"[Terrain]")
    for rel in ("textures/family.tga", "missions/terrain.pak"):
        write(campaigns[2], rel, b"campaign override")
    write(campaigns[2], "sound/common.wav", b"campaign audio")
    write(mco, "sound/common.wav", b"shared sound")
    for mod, text in zip(campaigns, (b"value\r\n", b"value \n", b"value")):
        write(mod, "objects/reencoded.csv", text)
    manifests = {core: {}, mc2x: {"dependencies": [core.name]},
                 mco: {"dependencies": [core.name]},
                 **{mod: {"dependencies": [mc2x.name]} for mod in campaigns}}

    def resolved(layers):
        result = {}
        for layer in layers:
            for path in (layer / "data").rglob("*"):
                if path.is_file():
                    result.setdefault(path.relative_to(layer).as_posix(), path.read_bytes())
        return result

    loadouts = [[mod, mc2x, core, stock] for mod in campaigns] + [[mco, core, stock]]
    before = [resolved(layers) for layers in loadouts]
    pa.prune_campaign_copies(tmp_path, manifests)

    assert [resolved(layers) for layers in loadouts] == before
    assert override.read_bytes() == b"stock"
    assert (core / "data/sound/common.wav").read_bytes() == b"shared sound"
    assert (mc2x / "data/textures/family.tga").read_bytes() == b"shared texture"
    assert (mc2x / "data/missions/terrain.pak").read_bytes() == b"shared terrain"
    for owner in (*campaigns[:2], mc2x, mco):
        assert not (owner / "data/sound/common.wav").exists()
    for mod in campaigns[:2]:
        assert not (mod / "data/textures/family.tga").exists()
        assert not (mod / "data/missions/terrain.pak").exists()
        assert (mod / "data/missions/scout.pak").is_file()
        assert (mod / "data/textures/missing.tga").is_file()


def test_import_reads_declared_compat_core_table_alias(tmp_path):
    mods = tmp_path / "mods"
    family = mods / "mc2x-compat"
    core = mods / "compat-core"
    family.mkdir(parents=True)
    core.mkdir()
    (family / "mod.json").write_text('{"dependencies":["compat-core"]}')
    name = "data/objects/object2.pak"
    with zipfile.ZipFile(core / "mod.mc2pak", "w") as pack:
        pack.writestr(name, b"obsolete")
    with zipfile.ZipFile(core / "mod-3.mc2pak", "w") as pack:
        pack.writestr("table.pak", b"current")
        pack.writestr("mc2pak.aliases", f"{name}\ttable.pak\tcore\n")
    manifest = core / ".release-packs"
    manifest.write_text("mod-3.mc2pak\n")
    assert imp.asset_bytes([family], name) == b"current"
    manifest.write_text("")
    assert imp.asset_bytes([family], name) is None


def test_release_typed_text_keys_preserve_values_and_sections():
    from assets.pack_assets import campaign_match

    raw = b'[Model]\r\nst Name = "Mad Cat" \r\n'
    assert campaign_match(raw, ".fit", b'[Model]\nst name = "Mad Cat"\n', ".fit") == "text-identical"
    assert campaign_match(raw, ".fit", b'[Model]\nst name = "mad cat"\n', ".fit") is None
    assert campaign_match(raw, ".fit", b'[model]\nst name = "Mad Cat"\n', ".fit") is None


def test_release_tier_aliases_keep_both_lookup_paths(tmp_path):
    from assets import pack_assets as pa
    from PIL import Image

    members = []
    for tier, options in [(128, {}), (256, {"compression": "tga_rle"})]:
        rel = f"data/tgl/{tier}/object.tga"
        path = tmp_path / rel
        path.parent.mkdir(parents=True)
        Image.new("RGB", (8, 8), "blue").save(path, **options)
        members.append((path, rel))
    pa.pack_release_parts(tmp_path, "mod.mc2pak", "demo", members)
    with zipfile.ZipFile(tmp_path / "mod.mc2pak") as archive:
        assert archive.read("mc2pak.aliases") == b"data/tgl/256/object.tga\tdata/tgl/128/object.tga\tdemo\n"


def test_release_packs_declare_the_sound_pack_wherever_it_ships():
    """rel01 review Astra 2: a base-manifest sound pack is still declared by every campaign whose sounds it holds."""
    sound = {"paks/sound.mc2pak": {"members": ["stock/stock/data/sound/a.wav", "mods/campaign/data/sound/b.wav"]}}
    packs = {"mods/Campaign/mod.mc2pak": {}, "mods/quiet/mod.mc2pak": {}}
    mounts = {"Campaign": ["paks/shared-1.mc2pak"]}
    assert imp.release_pack_declarations("Campaign", mounts, sound, packs) == [
        "paks/shared-1.mc2pak", "paks/sound.mc2pak", "mod.mc2pak"]
    assert imp.release_pack_declarations("quiet", mounts, sound, packs) == ["mod.mc2pak"]
    assert imp.release_pack_declarations("Campaign", mounts, {}, packs) == ["paks/shared-1.mc2pak", "mod.mc2pak"]


def test_environment_check_names_old_python_and_missing_pillow(monkeypatch):
    assert imp.environment_problem() is None
    old = type("V", (tuple,), {"major": 3, "minor": 12})((3, 12, 1, "final", 0))
    monkeypatch.setattr(imp.sys, "version_info", old)
    assert "Python 3.14 or newer" in imp.environment_problem()
    monkeypatch.undo()
    monkeypatch.setattr(imp.importlib.util, "find_spec", lambda name: None)
    assert "Pillow" in imp.environment_problem()
    monkeypatch.setattr(imp, "environment_problem", lambda: "no")
    assert imp.main(["--auto"]) == 1


def test_dependency_textures_beat_a_rival_layers_exact_128(tmp_path):
    """Exodus (mco-compat) names maddog.tga; MC2X ships a different one at tgl/128 and would win on the Omnitech UVs."""
    def put(root, size, name, data):
        (root / "data/tgl" / size).mkdir(parents=True, exist_ok=True)
        (root / "data/tgl" / size / name).write_bytes(data)
    mco, mc2x, out = tmp_path / "mco", tmp_path / "mc2x", tmp_path / "out"
    put(mco, "512", "MadDog.tga", b"omnitech")
    put(mco, "512", "same.tga", b"same")
    put(mco, "512", "only_mco.tga", b"only")
    put(mc2x, "128", "maddog.tga", b"mc2x")
    put(mc2x, "128", "same.tga", b"same")
    put(out, "128", "shipped.tga", b"own")
    put(mc2x, "128", "shipped.tga", b"mc2x")
    (out / "data/tgl/vulture.tgl").write_bytes(
        b"\0".join(rb"D:\MCO\MadDog\MadDog.tga same.tga only_mco.tga shipped.tga".split()))
    assert imp.ship_dependency_textures(out, [mco / "data"], [mc2x / "data"]) == ["maddog.tga"]
    assert (out / "data/tgl/128/maddog.tga").read_bytes() == b"omnitech"
    assert (out / "data/tgl/128/shipped.tga").read_bytes() == b"own"
    assert not (out / "data/tgl/128/same.tga").exists() and not (out / "data/tgl/128/only_mco.tga").exists()
