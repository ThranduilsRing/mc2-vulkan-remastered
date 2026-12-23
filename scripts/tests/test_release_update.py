"""The 0.1.3 update package: previous release + one update zip == the full cut (owner 12-08: ship only the exe and an extras pak)."""
from __future__ import annotations

import io
import sys
import zipfile
import zlib
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import release_update as ru  # noqa: E402

pytest.importorskip("numpy")


def make_zip(path: Path, files: dict[str, bytes]) -> None:
    with zipfile.ZipFile(path, "w") as archive:
        for name, data in files.items():
            archive.writestr(name, data)


def list_parts(folder: Path) -> None:
    """The cut's own list of its parts, as build_release.sh writes it beside the zips."""
    (folder / "SHA256SUMS.txt").write_text("".join(f"{'0' * 64} *{p.name}" + chr(10) for p in sorted(folder.glob("*.zip"))), encoding="utf-8")


@pytest.fixture
def cut(tmp_path, monkeypatch):
    prior, current, engine = tmp_path / "prior", tmp_path / "current", tmp_path / "engine"
    for d in (prior, current, engine / "shaders/vulkan"):
        d.mkdir(parents=True)
    old = {"mc2.exe": b"old", "shaders/vulkan/a.spv": b"a1", "shaders/vulkan/gone.spv": b"g", "data/art/stock.tga": b"t",
           "data/art/changed.tga": b"c1", "paks/loose.mc2pak": b"pak", "license.txt": b"L", "INSTALL.txt": b"old guide"}
    new = {"mc2.exe": b"new", "shaders/vulkan/a.spv": b"a2", "data/art/stock.tga": b"t", "data/art/changed.tga": b"c2",
           "data/art/menu.ktx2": b"K" * 2000, "data/art/CREDITS-menu.txt": b"credit", "data/missile_models/m.ase": b"mesh", "paks/loose.mc2pak": b"pak",
           "license.txt": b"L", "INSTALL.txt": b"full cut guide", "tools/old_tool.py": b"x",
           "tools/mech_import/.gitignore": b"*.pyc"}
    make_zip(prior / "mc2-base-pt1.zip", old | {"tools/old_tool.py": b"x"})
    make_zip(prior / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}"})
    make_zip(current / "mc2-base-pt1.zip", new)
    make_zip(current / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}"})
    (current / "SHA256SUMS.txt").write_text("".join(f"{'0' * 64} *{name}\n" for name in ("mc2-base-pt1.zip", "mc2-campaigns-pt1.zip")), encoding="utf-8")
    (engine / "shaders/vulkan/a.spv").write_bytes(b"a2")
    for name in ru.ENGINE_FILES:
        (engine / name).write_bytes(b"exe " + name.encode())
    head = {"modkit/START-HERE.txt": b"start", "modkit/tools/kit.py": b"kit", "CREDITS.txt": b"credits"}
    monkeypatch.setattr(ru, "head_files", lambda repo: head)
    monkeypatch.setattr(ru, "check_engine", lambda engine: "a" * 40)
    out = tmp_path / "out"
    args = SimpleNamespace(prior=prior, current=current, engine=engine, out=out, version="0.1.3", repo=ROOT, scratch=tmp_path,
                           installed_update=[], no_installed_update=True, base_version="0.1.4", base_url="https://example.invalid/releases/vulkan-0.1.4",
                           new_files=new)
    return args


def names(zip_path: Path) -> set[str]:
    with zipfile.ZipFile(zip_path) as package:
        return set(package.namelist())


def test_update_carries_the_new_exes_loose_files_and_one_extras_pak(cut):
    assert ru.build(cut) == 0
    update = cut.out / "mc2-update-0.1.3.zip"
    loose = names(update)
    assert {"mc2.exe", "crashpad_handler.exe", "Mission Editor.exe", "shaders/vulkan/a.spv", "data/art/changed.tga", "data/art/CREDITS-menu.txt", "modkit/START-HERE.txt", "modkit/tools/kit.py", "CREDITS.txt",
            "INSTALL.txt", "RELEASE_README.md", ru.EXTRAS_PAK} <= loose
    # unchanged files and the previous release's pak stay out; new data the VFS reads is in the pak, not loose
    assert not loose & {"data/art/stock.tga", "paks/loose.mc2pak", "data/art/menu.ktx2", "data/missile_models/m.ase"}
    with zipfile.ZipFile(update) as package:
        pak = zipfile.ZipFile(io.BytesIO(package.read(ru.EXTRAS_PAK)))
        assert {"data/art/menu.ktx2", "data/missile_models/m.ase"} <= set(pak.namelist())
        assert "data/art/changed.tga" not in pak.namelist()
        assert package.read("mc2.exe") == b"exe mc2.exe"
    assert (cut.out / "SHA256SUMS.txt").read_text().count("mc2-update-0.1.3.zip") == 1


def test_a_changed_data_file_stays_loose_so_it_beats_the_older_loose_copy(cut):
    ru.build(cut)
    assert "data/art/changed.tga" in names(cut.out / "mc2-update-0.1.3.zip")
    assert ru.plan_update(ru.index_zips(cut.prior, "*.zip"), ru.index_zips(cut.current, "*.zip"), {}, cut.engine).packed.keys() \
        == {"data/art/menu.ktx2", "data/missile_models/m.ase"}


def test_git_metadata_in_the_cut_never_reaches_the_update(cut):
    ru.build(cut)
    assert not any(n.endswith(".gitignore") for n in names(cut.out / "mc2-update-0.1.3.zip"))


def test_removed_shaders_are_reported_and_the_previous_files_are_not_deleted_by_the_update(cut, capsys):
    ru.build(cut)
    assert "shaders/vulkan/gone.spv" in capsys.readouterr().out
    plan = ru.plan_update(ru.index_zips(cut.prior, "*.zip"), ru.index_zips(cut.current, "*.zip"), {}, cut.engine)
    assert plan.removed == ["shaders/vulkan/gone.spv"]


def test_verify_fails_when_the_update_misses_a_new_file(cut):
    ru.build(cut)
    prior, current = ru.index_zips(cut.prior, "*.zip"), ru.index_zips(cut.current, "*.zip")
    update = cut.out / "mc2-update-0.1.3.zip"
    assert ru.verify_update(prior, current, update, ru.head_files(ROOT)) == []
    broken = cut.out / "broken.zip"
    with zipfile.ZipFile(update) as source, zipfile.ZipFile(broken, "w") as sink:
        for info in source.infolist():
            if info.filename != "shaders/vulkan/a.spv":
                sink.writestr(info, source.read(info.filename))
    problems = ru.verify_update(prior, current, broken, ru.head_files(ROOT))
    assert any("shaders/vulkan/a.spv" in p for p in problems)


def test_a_changed_pak_or_changed_campaign_is_refused(cut):
    make_zip(cut.current / "mc2-base-pt1.zip", {"paks/loose.mc2pak": b"different", "shaders/vulkan/a.spv": b"a2"})
    with pytest.raises(SystemExit, match="paks changed"):
        ru.build(cut)
    make_zip(cut.current / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"[]"})
    with pytest.raises(SystemExit, match="campaigns changed"):
        ru.build(cut)


def test_shader_files_that_differ_from_the_engine_build_are_refused(cut):
    (cut.engine / "shaders/vulkan/a.spv").write_bytes(b"other")
    with pytest.raises(SystemExit, match="shader"):
        ru.build(cut)


def test_guides_explain_both_install_paths_and_leave_no_template_tokens():
    guides = ru.render_guides(ROOT, "0.1.3", "mc2-update-0.1.3.zip", 123_400_000, "https://example.invalid/vulkan-0.1.4", "0.1.2, 0.1.3 or 0.1.4")
    assert set(guides) == {"INSTALL.txt", "RELEASE_README.md"}
    for name, data in guides.items():
        text = data.decode("utf-8")
        assert "mc2-update-0.1.3.zip" in text and "123.4 MB" in text and "https://example.invalid/vulkan-0.1.4" in text, name
        assert "the 0.1.2, 0.1.3 or 0.1.4 game" in " ".join(text.split()), name
        assert "mc2-base-pt1.zip" in text and "@" not in text.replace("@Methuselas", ""), name
        assert "Download all" not in text, name
    assert guides["INSTALL.txt"].decode("ascii")
    assert "2) Do NOT install" in guides["INSTALL.txt"].decode()


def test_check_release_docs_accepts_the_update_only_upload_set(cut):
    import check_release_docs as docs
    ru.build(cut)
    notes = cut.out.parent / "notes.md"
    size = (cut.out / "mc2-update-0.1.3.zip").stat().st_size / 1e6
    notes.write_text(f"Download mc2-update-0.1.3.zip ({size:.1f} MB). New players start from mc2-base-pt1.zip and mc2-campaigns-pt1.zip "
                     "of the 0.1.2 release.\n", encoding="utf-8")
    assert docs.check(cut.out, [notes], []) == []
    notes.write_text("There is no update zip named here.\n", encoding="utf-8")
    assert any("does not name mc2-update-0.1.3.zip" in p for p in docs.check(cut.out, [notes], []))


def test_a_licence_notice_changed_in_the_base_zips_ships_although_the_old_campaign_zips_carry_the_old_copy(cut):
    """Every zip carries licenses/; the campaigns are the previous release's bytes, so their copy is the stale one."""
    make_zip(cut.prior / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}", "licenses/x.txt": b"old terms"})
    make_zip(cut.current / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}", "licenses/x.txt": b"old terms"})
    with zipfile.ZipFile(cut.current / "mc2-base-pt1.zip", "a") as base:
        base.writestr("licenses/x.txt", b"new terms")
    assert ru.build(cut) == 0
    with zipfile.ZipFile(cut.out / "mc2-update-0.1.3.zip") as package:
        assert package.read("licenses/x.txt") == b"new terms"


@pytest.mark.parametrize("base,old,new", [(b"a", b"b", b"b"), (b"a", b"b", b"c"), (b"a", b"b", b"a"), (None, b"b", b"b"), (None, b"b", b"c")])
def test_supported_installs(cut, base, old, new):
    name = "data/art/regression.tga"
    make_zip(cut.prior / "mc2-base-pt1.zip", {name: base} if base else {})
    make_zip(cut.current / "mc2-base-pt1.zip", {name: new, "shaders/vulkan/a.spv": b"a2"})   # the cut carries the engine's shader
    old_zip = cut.prior.parent / "mc2-update-0.1.4.zip"
    make_zip(old_zip, {name: old})
    # Exercise the public build path so the base fails on missing content, not a new API.
    cut.installed_update, cut.no_installed_update = [old_zip], False
    assert ru.build(cut) == 0
    with zipfile.ZipFile(cut.out / "mc2-update-0.1.3.zip") as package:
        assert name in package.namelist(), "supported install requires a loose replacement"
        assert package.read(name) == new
    make_zip(cut.prior / old_zip.name, {name: old})
    with pytest.raises(SystemExit, match=old_zip.name):
        ru.build(cut)


def test_prior_rejects_update_zip(cut):
    make_zip(cut.prior / "mc2-update-0.1.4.zip", {})
    with pytest.raises(SystemExit, match="mc2-update-0.1.4.zip"):
        ru.build(cut)


def test_finished_zip_guard_failure(cut, monkeypatch):
    def scan(path):
        assert zipfile.is_zipfile(path)
        return ["forbidden payload"]
    monkeypatch.setattr(ru.release_asset_guard, "scan", scan)
    with pytest.raises(SystemExit, match="forbidden payload"):
        ru.build(cut)


def test_verify_respects_existing_loose_file(cut):
    ru.build(cut)
    update = cut.out / "mc2-update-0.1.3.zip"
    prior = ru.index_zips(cut.prior, "*.zip")
    name = "data/art/menu.ktx2"
    prior[name] = ru.Member(name, 3, 0, cut.prior / "mc2-base-pt1.zip")
    problems = ru.verify_update(prior, ru.index_current(cut.current), update, ru.head_files(ROOT))
    assert any(name in problem for problem in problems)


def test_a_tree_maker_set_ships_whole_so_the_guard_can_check_it_against_its_manifest(cut):
    tree = {"data/tree_maker/manifest.json": b"m", "data/tree_maker/models.json": b"{}", "data/tree_maker/oak.glb": b"G"}
    make_zip(cut.prior / "mc2-base-pt1.zip", tree)
    make_zip(cut.current / "mc2-base-pt1.zip", tree | {"data/tree_maker/models.json": b"[]", "data/tree_maker/.gitignore": b"*"})
    plan = ru.plan_update(ru.index_prior(cut.prior), ru.index_current(cut.current), {}, cut.engine)
    assert set(plan.loose) >= set(tree) and not plan.packed   # loose: the base holds every one of them loose
    assert "data/tree_maker/.gitignore" not in plan.loose      # the whole set, never the metadata the first pass skips
    make_zip(cut.current / "mc2-base-pt1.zip", tree)
    plan = ru.plan_update(ru.index_prior(cut.prior), ru.index_current(cut.current), {}, cut.engine)
    assert not any(n.startswith("data/tree_maker/") for n in plan.loose)
    plan = ru.plan_update({}, {k: ru.Member(k, len(v), zlib.crc32(v), cut.prior) for k, v in tree.items()}, {}, cut.engine)
    assert set(plan.packed) == {"data/tree_maker/oak.glb"}
    assert {"data/tree_maker/models.json", "data/tree_maker/manifest.json"} <= set(plan.loose)


def test_update_over_an_older_update_with_its_own_extras_pak(cut, tmp_path, capsys):
    """The real shape of mc2-update-0.1.4.zip: built by this tool, with paks/extras.mc2pak. One new zip serves both installs."""
    new = cut.new_files
    make_zip(cut.prior / "mc2-base-pt1.zip",
             {k: v for k, v in new.items() if k not in ("data/art/menu.ktx2", "data/missile_models/m.ase")} | {"data/art/back.tga": b"a"})
    cut14 = tmp_path / "cut14"
    cut14.mkdir()
    make_zip(cut14 / "mc2-base-pt1.zip", new | {"data/art/back.tga": b"b", "data/art/keep14.ktx2": b"k" * 300,
                                             "data/art/chg14.ktx2": b"x" * 300})
    make_zip(cut14 / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}"})
    list_parts(cut14)
    old = SimpleNamespace(**{**vars(cut), "current": cut14, "out": tmp_path / "out14", "version": "0.1.4", "installed_update": []})
    assert ru.build(old) == 0
    old_zip = old.out / "mc2-update-0.1.4.zip"
    with zipfile.ZipFile(old_zip) as package:
        assert "data/art/back.tga" in package.namelist()
        assert {"data/art/keep14.ktx2", "data/art/chg14.ktx2"} <= set(zipfile.ZipFile(io.BytesIO(package.read(ru.EXTRAS_PAK))).namelist())
    # the new cut: back.tga changed back to the base copy, keep14 unchanged since 0.1.4, chg14 changed again
    make_zip(cut.current / "mc2-base-pt1.zip", new | {"data/art/back.tga": b"a", "data/art/keep14.ktx2": b"k" * 300, "data/art/chg14.ktx2": b"y" * 300})
    prior, current, head = ru.index_prior(cut.prior), ru.index_current(cut.current), ru.head_files(ROOT)
    assert ru.build(cut) == 0   # with --no-installed-update back.tga is left out; only the second way of verify sees it
    update = cut.out / "mc2-update-0.1.3.zip"
    assert ru.verify_update(prior, current, update, head) == []
    assert any("data/art/back.tga" in p for p in ru.verify_update(prior, current, update, head, [old_zip]))
    cut.installed_update, cut.no_installed_update = [old_zip], False
    capsys.readouterr()
    assert ru.build(cut) == 0
    assert "verify (base, base+mc2-update-0.1.4.zip): PASS" in capsys.readouterr().out
    with zipfile.ZipFile(update) as package:
        assert package.read("data/art/back.tga") == b"a"
        pak = zipfile.ZipFile(io.BytesIO(package.read(ru.EXTRAS_PAK)))
        assert {"data/art/keep14.ktx2", "data/art/chg14.ktx2", "data/art/menu.ktx2"} <= set(pak.namelist())   # replaces the old extras
        assert pak.read("data/art/chg14.ktx2") == b"y" * 300
    assert ru.verify_update(prior, current, update, head, [old_zip]) == []
    assert ru.release_asset_guard.scan(update) == []


def test_base_version_and_base_url_have_no_default(cut, monkeypatch):
    for missing in ("--base-version", "--base-url"):
        argv = ["release_update.py", "build", "--prior", str(cut.prior), "--current", str(cut.current), "--engine", str(cut.engine),
                "--out", str(cut.out), "--version", "0.1.5", "--base-version", "0.1.4", "--base-url", "https://example.invalid/x"]
        i = argv.index(missing)
        del argv[i:i + 2]
        monkeypatch.setattr(sys, "argv", argv)
        with pytest.raises(SystemExit) as exc:
            ru.main()
        assert exc.value.code == 2


def test_the_finished_zip_passes_the_real_asset_guard_and_its_guides_name_the_base(cut):
    assert ru.build(cut) == 0
    update = cut.out / "mc2-update-0.1.3.zip"
    assert ru.release_asset_guard.scan(update) == []
    with zipfile.ZipFile(update) as package:
        for guide in ru.GUIDES:
            text = " ".join(package.read(guide).decode("utf-8").split())
            assert "https://example.invalid/releases/vulkan-0.1.4" in text and "0.1.4 game" in text and "0.1.2" not in text, guide


def test_the_installed_updates_must_be_named_or_explicitly_none(cut, tmp_path):
    cut.no_installed_update = False
    with pytest.raises(SystemExit, match="--installed-update"):
        ru.build(cut)
    old_zip = tmp_path / "mc2-update-0.1.4.zip"
    make_zip(old_zip, {})
    cut.installed_update, cut.no_installed_update = [old_zip], True
    with pytest.raises(SystemExit, match="exactly one"):
        ru.build(cut)
    cut.installed_update, cut.no_installed_update = [tmp_path / "mc2-base-pt1.zip"], False
    with pytest.raises(SystemExit, match="not a published update"):
        ru.build(cut)


def test_out_is_never_the_folder_of_an_input(cut):
    cut.out.mkdir()
    old_zip = cut.out / "mc2-update-0.1.4.zip"
    make_zip(old_zip, {})
    cut.installed_update, cut.no_installed_update = [old_zip], False
    with pytest.raises(SystemExit, match="--installed-update"):
        ru.build(cut)
    assert old_zip.is_file()
    cut.installed_update, cut.no_installed_update, cut.out = [], True, cut.prior
    with pytest.raises(SystemExit, match="--prior"):
        ru.build(cut)
    assert not (cut.prior / "SHA256SUMS.txt").exists()


def test_pak_aliases_match_whatever_their_case():
    blob = io.BytesIO()
    with zipfile.ZipFile(blob, "w") as pak:
        pak.writestr("data/Art/Menu.ktx2", b"K")
        pak.writestr("mc2pak.aliases", "data/Art/Copy.ktx2\tdata/Art/Menu.ktx2\tsrc\n")
    members = ru.pak_members(blob.getvalue())
    assert members["data/art/copy.ktx2"].crc == members["data/art/menu.ktx2"].crc


def test_an_older_extras_pak_that_would_stay_mounted_with_dropped_files_is_refused(cut, tmp_path):
    new = cut.new_files
    make_zip(cut.prior / "mc2-base-pt1.zip", new)
    cut14 = tmp_path / "cut14"
    cut14.mkdir()
    make_zip(cut14 / "mc2-base-pt1.zip", new | {"data/art/only14.ktx2": b"o" * 300})
    make_zip(cut14 / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}"})
    list_parts(cut14)
    old = SimpleNamespace(**{**vars(cut), "current": cut14, "out": tmp_path / "out14", "version": "0.1.4"})
    assert ru.build(old) == 0
    cut.installed_update, cut.no_installed_update = [old.out / "mc2-update-0.1.4.zip"], False
    with pytest.raises(SystemExit, match="only14.ktx2"):   # the new cut has no new packed data: the old pak is not replaced
        ru.build(cut)
    cut.installed_update, cut.no_installed_update = [], True   # built without naming 0.1.4: verify alone must still see it
    assert ru.build(cut) == 0
    problems = ru.verify_update(ru.index_prior(cut.prior), ru.index_current(cut.current), cut.out / "mc2-update-0.1.3.zip", {},
                                [old.out / "mc2-update-0.1.4.zip"])
    assert any("data/art/only14.ktx2" in p for p in problems)


def test_a_file_an_older_update_left_on_disk_and_this_release_dropped_fails_verify(cut, tmp_path):
    old_zip = tmp_path / "mc2-update-0.1.4.zip"
    mod = "mods/magic-ballistic-weapons/data/objects/effects.csv"
    make_zip(old_zip, {"data/missions/only14.fit": b"o", "tools/only14.txt": b"o", mod: b"o", "modkit/gone.py": b"o",
                       "shaders/vulkan/gone.spv": b"g2"})   # gone.spv: a base file 0.1.4 changed, dropped from this release
    cut.installed_update, cut.no_installed_update = [old_zip], False
    assert ru.build(cut) == 1
    prior, current = ru.index_prior(cut.prior), ru.index_current(cut.current)
    problems = ru.verify_update(prior, current, cut.out / "mc2-update-0.1.3.zip", {}, [old_zip])
    for name in ("data/missions/only14.fit", "tools/only14.txt", mod, "shaders/vulkan/gone.spv", "modkit/gone.py"):
        assert any(name in p and "left by that update" in p for p in problems), name
    # the base's own copy of a dropped file stays on every base install alike: listed, never a verify failure
    assert not any(p.startswith("base:") and "gone.spv" in p for p in problems)
    assert {"shaders/vulkan/gone.spv", "tools/only14.txt", mod} <= set(ru.plan_update(prior, current, {}, cut.engine, [old_zip]).removed)


def test_another_update_in_out_is_refused_and_kept(cut):
    cut.out.mkdir()
    other = cut.out / "mc2-update-0.1.2.zip"
    make_zip(other, {})
    with pytest.raises(SystemExit, match="mc2-update-0.1.2.zip"):
        ru.build(cut)
    assert other.is_file()
    other.unlink()
    assert ru.build(cut) == 0 and ru.build(cut) == 0   # its own earlier zip is replaced
def test_verify_refuses_a_cut_that_gives_it_nothing_to_compare(cut, monkeypatch, capsys):
    """954: with an empty --current no data file was compared and verify said PASS."""
    ru.build(cut)
    update = cut.out / "mc2-update-0.1.3.zip"

    def verify(current):
        monkeypatch.setattr(sys, "argv", ["release_update.py", "verify", "--prior", str(cut.prior), "--current", str(current), "--update", str(update),
                                          "--repo", str(ROOT), "--no-installed-update"])
        return ru.main()

    capsys.readouterr()
    assert verify(cut.current) == 0
    assert ": PASS (" in capsys.readouterr().out
    empty, campaigns_only, guides_only = cut.scratch / "empty", cut.scratch / "campaigns", cut.scratch / "guides"
    for folder in (empty, campaigns_only, guides_only):
        folder.mkdir()
    make_zip(campaigns_only / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}"})
    make_zip(guides_only / "mc2-base-pt1.zip", {"INSTALL.txt": b"x", "license.txt": b"L"})
    list_parts(guides_only)
    for folder in (empty, cut.scratch / "absent", campaigns_only):
        with pytest.raises(SystemExit, match="no mc2-base-pt"):
            verify(folder)
    with pytest.raises(SystemExit, match="holds no file to compare"):
        verify(guides_only)
    assert "PASS" not in capsys.readouterr().out


def test_build_refuses_a_cut_without_base_zips_and_an_engine_without_shaders(cut):
    (cut.engine / "shaders/vulkan/a.spv").unlink()
    with pytest.raises(SystemExit, match="holds no shader file"):
        ru.build(cut)
    (cut.current / "mc2-base-pt1.zip").unlink()
    with pytest.raises(SystemExit, match="no mc2-base-pt"):
        ru.build(cut)


def _two_parts(cut, listed=("mc2-base-pt1.zip", "mc2-base-pt2.zip", "mc2-campaigns-pt1.zip")):
    """A cut of two base parts: part 1 holds an unchanged mission file, part 2 a mission file the update has to carry; the cut's own list names `listed`."""
    make_zip(cut.prior / "mc2-base-pt1.zip", {"data/missions/a.fit": b"a", "mc2.exe": b"old"})
    make_zip(cut.prior / "mc2-base-pt2.zip", {"data/missions/b.fit": b"b1"})
    make_zip(cut.current / "mc2-base-pt1.zip", {"data/missions/a.fit": b"a", "mc2.exe": b"new"})
    make_zip(cut.current / "mc2-base-pt2.zip", {"data/missions/b.fit": b"b2"})
    (cut.current / "SHA256SUMS.txt").write_text("".join(f"{'0' * 64} *{name}\n" for name in listed), encoding="utf-8")


@pytest.mark.parametrize("gone", ["mc2-base-pt2.zip", "mc2-base-pt1.zip"])
def test_a_cut_missing_a_part_is_no_cut(cut, gone):
    """954 r8: with part 2 removed the rest still passed ('1 files of the cut compared') although the changed file it held was never compared."""
    _two_parts(cut)
    ru.index_current(cut.current)
    (cut.current / gone).unlink()
    with pytest.raises(SystemExit, match="lacks|disagree"):
        ru.index_current(cut.current)


def test_a_cut_without_its_list_of_parts_is_no_cut(cut):
    _two_parts(cut)
    (cut.current / "SHA256SUMS.txt").unlink()
    with pytest.raises(SystemExit, match="lists no base"):
        ru.index_current(cut.current)


def test_a_cut_with_a_zip_its_list_does_not_name_is_no_cut(cut):
    _two_parts(cut, listed=("mc2-base-pt1.zip", "mc2-campaigns-pt1.zip"))
    with pytest.raises(SystemExit, match="not listed"):
        ru.index_current(cut.current)


def test_a_prior_release_with_a_gap_in_its_parts_is_refused(cut):
    _two_parts(cut)
    (cut.prior / "mc2-base-pt2.zip").rename(cut.prior / "mc2-base-pt3.zip")
    with pytest.raises(SystemExit, match="lacks mc2-base-pt2.zip"):
        ru.index_prior(cut.prior)
