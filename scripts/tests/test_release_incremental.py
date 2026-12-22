"""The incremental release cut: previous zips in, this build's engine over them, no tree models, campaigns repacked."""
from __future__ import annotations

import json
import sys
import zipfile

import pytest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import console_child  # noqa: E402
import release_incremental as inc  # noqa: E402


def make_zip(path: Path, files: dict[str, bytes]) -> None:
    with zipfile.ZipFile(path, "w") as archive:
        for name, data in files.items():
            archive.writestr(name, data)


def test_lane_keeps_previous_content_swaps_the_build_and_drops_trees_and_generated_files(tmp_path):
    prior, engine = tmp_path / "prior", tmp_path / "engine"
    prior.mkdir()
    (engine / "shaders/vulkan").mkdir(parents=True)
    (engine / "mc2.exe").write_bytes(b"new")
    (engine / "mc2res_64.dll").write_bytes(b"new")
    (engine / "Mission Editor.exe").write_bytes(b"new")
    (engine / "crashpad_handler.exe").write_bytes(b"new-crash")
    (engine / "shaders/vulkan/a.spv").write_bytes(b"new-spv")
    make_zip(prior / "mc2-base-pt1.zip", {
        "mc2.exe": b"old", "shaders/vulkan/old.spv": b"x", "data/missions/mc2_01.fit": b"fit",
        "data/model_overrides/models.json": b"{}", "data/model_overrides/tree/tree.glb": b"glb",
        "INSTALL.txt": b"old guide", "paks/loose.mc2pak": b"old pak", "paks/sound.mc2pak": b"sound"})
    make_zip(prior / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}", "mods/.release-campaigns.json": b"{}"})
    inc.cmd_lane(type("A", (), {"prior": prior, "engine": engine, "lane": tmp_path / "lane", "camp": tmp_path / "camp", "prior_commit": "HEAD", "tree_pack": Path("none")}))
    lane = tmp_path / "lane"
    assert (lane / "mc2.exe").read_bytes() == b"new"
    assert (lane / "crashpad_handler.exe").read_bytes() == b"new-crash"
    assert sorted(p.name for p in (lane / "shaders/vulkan").iterdir()) == ["a.spv"]
    assert (lane / "data/missions/mc2_01.fit").is_file() and (lane / "paks/sound.mc2pak").is_file()
    assert not (lane / "data/model_overrides/tree").exists()
    assert not (lane / "INSTALL.txt").exists() and not (lane / "paks/loose.mc2pak").exists()
    assert (tmp_path / "camp/mods/c/mod.json").is_file()


def make_pak(files: dict[str, bytes], aliases: str = "") -> bytes:
    import io
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w") as pak:
        pak.writestr("mc2pak.json", b'{"format":1}')   # stored, first: what pack_members demands
        for name, data in files.items():
            pak.writestr(name, data, zipfile.ZIP_DEFLATED)
        if aliases:
            pak.writestr("mc2pak.aliases", aliases)
    return buffer.getvalue()


def test_the_update_overlay_pak_is_unpacked_into_the_lane_so_the_cut_ships_its_content(tmp_path):
    """Lane 711: the stage copies data/ only, so 0.1.4's paks/extras.mc2pak (menu backdrop, missile models) was dropped from the cut."""
    prior, engine = tmp_path / "prior", tmp_path / "engine"
    prior.mkdir()
    (engine / "shaders/vulkan").mkdir(parents=True)
    for name in ("mc2.exe", "crashpad_handler.exe", "mc2res_64.dll", "Mission Editor.exe", "shaders/vulkan/a.spv"):
        (engine / name).write_bytes(b"new")
    make_zip(prior / "mc2-base-pt1.zip", {"data/missions/mc2_01.fit": b"fit", "data/hdr/sky_8k.ktx2": b"loose sky"})
    pak = make_pak({"data/art/mcl_menu_backdrop_d.ktx2": b"backdrop", "data/missile_models/lrm.ase": b"ase",
                    "data/hdr/sky_8k.ktx2": b"pak sky", "data/tree_maker/tm_a_1_l0_2.ktx2": b"tex"},
                   "data/tree_maker/tm_b_1_l0_2.ktx2\tdata/tree_maker/tm_a_1_l0_2.ktx2\textras\n")
    make_zip(prior / "mc2-update-0.1.4.zip", {"paks/extras.mc2pak": pak, "data/tree_maker/manifest.json": b"{}"})
    make_zip(prior / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}"})
    inc.cmd_lane(type("A", (), {"prior": prior, "engine": engine, "lane": tmp_path / "lane", "camp": tmp_path / "camp", "prior_commit": "HEAD", "tree_pack": Path("none")}))
    lane = tmp_path / "lane"
    assert (lane / "data/art/mcl_menu_backdrop_d.ktx2").read_bytes() == b"backdrop"
    assert (lane / "data/missile_models/lrm.ase").read_bytes() == b"ase"
    assert not (lane / "data/tree_maker").exists()
    assert (lane / "data/hdr/sky_8k.ktx2").read_bytes() == b"loose sky"            # loose wins over the pak, as at runtime
    assert not (lane / "paks/extras.mc2pak").exists() and not (lane / "mc2pak.json").exists()


def test_an_unsafe_overlay_member_fails_the_lane(tmp_path):
    (tmp_path / "paks").mkdir()
    (tmp_path / "paks/extras.mc2pak").write_bytes(make_pak({"../escape.txt": b"x"}))
    try:
        inc.unpack_update_overlay(tmp_path)
    except SystemExit as exc:
        assert "unsafe member" in str(exc)
    else:
        raise AssertionError("an unsafe pak member was unpacked")
    assert not (tmp_path.parent / "escape.txt").exists()

def test_pack_campaigns_rewrites_the_catalogue_for_the_new_part_count(tmp_path):
    camp = tmp_path / "camp"
    (camp / "mods/c").mkdir(parents=True)
    (camp / "mods/c/mod.json").write_text("{}")
    (camp / "mods/.release-campaigns.json").write_text(json.dumps({"parts": 3, "campaigns": [], "packs": {}}))
    paths = inc.pack_campaigns(camp, tmp_path / "out")
    assert [p.name for p in paths] == ["mc2-campaigns-pt1.zip"]
    with zipfile.ZipFile(paths[0]) as archive:
        assert json.loads(archive.read(inc.CATALOGUE))["parts"] == 1
        assert archive.namelist().count(inc.CATALOGUE) == 1


def test_spv_manifest_parses_text_and_binary_mode_sha256sum_lines():
    import test_release_zip_install as release
    digest = "ab" * 32
    text = f"{digest}  a.comp.spv\n{digest} *b.frag.spv\n"
    assert release.parse_spv_manifest(text) == {"a.comp.spv": digest, "b.frag.spv": digest}


def test_linux_install_notes_name_real_zips_pass_the_docs_check_and_mark_campaigns_optional(tmp_path):
    import build_release_linux as linux
    import check_release_docs as docs
    out, stage = tmp_path / "zips", tmp_path / "stage"
    out.mkdir()
    stage.mkdir()
    make_zip(out / "mc2-base-pt1.zip", {"data/a.txt": b"a", "mc2.exe": b"x"})
    make_zip(out / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}"})
    linux.write_install_notes(stage, out, bundled=False)
    text = (stage / "INSTALL-LINUX.txt").read_text(encoding="utf-8")
    assert "@DATA_STEP@" not in text and "Optional" in text and "sha256sum -c" in text
    assert docs.check_doc("INSTALL-LINUX.txt", text, docs.uploads(out), must_list=False) == []
    # the repo template itself carries a token: it must never be the document the cut checks
    template = (ROOT / "release" / "INSTALL-LINUX.txt").read_text(encoding="utf-8")
    assert docs.check_doc("t", template, docs.uploads(out), must_list=False) == ["t: unrendered template token"]


def test_verify_packs_accepts_the_recook_manifest_schema_with_no_loose_list_or_member_lists(tmp_path):
    import hashlib
    import test_release_zip_install as release
    (tmp_path / "paks").mkdir()
    (tmp_path / "mods").mkdir()
    units = {}
    for name in ("loose", "stock"):
        path = tmp_path / "paks" / f"{name}.mc2pak"
        make_zip(path, {"mc2pak.json": b"{}", "data/a.txt": b"a"})
        units[f"paks/{name}.mc2pak"] = {"sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                                        "bytes": path.stat().st_size, "files": 1}
    (tmp_path / "paks/pack-manifest.json").write_text(json.dumps({"schema": "mc2-pack-manifest/2", "units": units}))
    (tmp_path / "mods/.release-campaigns.json").write_text(json.dumps({"packs": {}, "campaigns": []}))
    assert release.verify_packs(tmp_path) == []
    units["paks/stock.mc2pak"]["bytes"] += 1
    (tmp_path / "paks/pack-manifest.json").write_text(json.dumps({"units": units}))
    assert release.verify_packs(tmp_path) == ["Pack size differs from deploy manifest: paks/stock.mc2pak"]


def test_the_sand_layer_is_staged_sha_checked_and_required_only_when_the_engine_uses_it(tmp_path, monkeypatch):
    import release_packer as packer
    data = b"sand"
    monkeypatch.setitem(packer.LATE_DATA, packer.SAND_LAYER, hashlib_sha(data))
    late, stage = tmp_path / "late", tmp_path / "stage"
    late.mkdir()
    monkeypatch.setenv("MC2_RELEASE_SAND", "0")
    inc.stage_late_data(stage, late)                                    # absent and unused: fine
    assert not (stage / "gamedata" / packer.SAND_LAYER).exists()
    monkeypatch.setenv("MC2_RELEASE_SAND", "1")
    try:
        inc.stage_late_data(stage, late)
        raise AssertionError("a missing sand layer must fail when the engine uses it")
    except SystemExit as exc:
        assert "does not exist" in str(exc)
    (late / "beach_sand_normal.ktx2").write_bytes(b"other")
    try:
        inc.stage_late_data(stage, late)
        raise AssertionError("a wrong sand layer must fail")
    except SystemExit as exc:
        assert "not the accepted" in str(exc)
    (late / "beach_sand_normal.ktx2").write_bytes(data)
    inc.stage_late_data(stage, late)
    assert (stage / "gamedata" / packer.SAND_LAYER).read_bytes() == data
    assert packer.is_volatile(packer.SAND_LAYER) is False   # data/ is stable by default...
    assert packer.is_volatile(packer.SAND_LAYER, tuple(packer.LATE_DATA))   # ...and pack_base flags it volatile


def test_the_verifier_demands_the_sand_layer_with_its_sha_when_the_engine_uses_it(tmp_path, monkeypatch):
    import release_packer as packer
    import test_release_zip_install as release
    monkeypatch.setenv("MC2_RELEASE_SAND", "1")
    problems = [p for p in release.verify_tree(tmp_path) if "sand layer" in p]
    assert problems and "missing" in problems[0]
    target = tmp_path / packer.SAND_LAYER
    target.parent.mkdir(parents=True)
    target.write_bytes(b"wrong")
    assert any("differs" in p for p in release.verify_tree(tmp_path) if "sand layer" in p)
    monkeypatch.setenv("MC2_RELEASE_SAND", "0")
    assert not [p for p in release.verify_tree(tmp_path) if "sand layer" in p]


def test_the_interface_remaster_sets_are_pinned_staged_sha_checked_and_verified(tmp_path):
    import hashlib
    import release_packer as packer
    import test_release_zip_install as release
    loading, menu = packer.ui_remaster_pins(("loading",)), packer.ui_remaster_pins(("menu",))
    assert len(loading) == 105 and all(rel.startswith("data/art/mcl_load") for rel in loading)
    frames = ["data/art/mcl_splashscreen_frame_1.tga", "data/art/mcl_splashscreen_frame_2.tga"]
    assert [rel for rel in sorted(menu) if "/x4/" not in rel] == frames
    # The 4x main-menu widget set: exactly one pinned x4 file per widget of every manifest sheet that lists "hires": 4 (an incomplete set
    # makes the engine fall back to the 1x widgets for the whole sheet), and basenames are unique because the input folder is flat.
    import json
    manifest = json.loads((Path(__file__).resolve().parents[2] / "data/art/ui/manifest.json").read_text(encoding="utf-8"))["sheets"]
    want = {f"data/art/ui/{key}/x4/{name}.png" for key, sheet in manifest.items() if sheet.get("hires") == 4 for name in sheet["widgets"]}
    assert want and {rel for rel in menu if "/x4/" in rel} == want
    assert len({Path(rel).name for rel in menu}) == len(menu)
    pins = packer.ui_remaster_pins()
    assert len(pins) == 105 + len(menu) and not set(loading) & set(menu)
    data = {rel: rel.encode() for rel in list(pins)[:2]}
    small = {rel: hashlib.sha256(b).hexdigest() for rel, b in data.items()}
    src, stage = tmp_path / "src", tmp_path / "stage"
    src.mkdir()
    for rel, b in data.items():
        (src / Path(rel).name).write_bytes(b)
    assert packer.stage_ui_remaster(stage, src, small) == 2
    assert (stage / "gamedata" / next(iter(data))).read_bytes() == next(iter(data.values()))
    (src / Path(next(iter(data))).name).write_bytes(b"other")
    for bad, text in ((None, "not the accepted"),):
        try:
            packer.stage_ui_remaster(tmp_path / "stage2", src, small)
            raise AssertionError("a changed remaster file must fail the cut")
        except SystemExit as exc:
            assert text in str(exc)
    (src / Path(next(iter(data))).name).unlink()
    try:
        packer.stage_ui_remaster(tmp_path / "stage3", src, small)
        raise AssertionError("a missing remaster file must fail the cut")
    except SystemExit as exc:
        assert "does not exist" in str(exc)
    (tmp_path / "empty-install").mkdir()
    problems = release.verify_tree(tmp_path / "empty-install")
    assert any(f"remaster art missing ({len(pins)} files" in p for p in problems)


def hashlib_sha(data: bytes) -> str:
    import hashlib
    return hashlib.sha256(data).hexdigest()


def test_omni_tables_are_required_or_the_cut_fails_closed(tmp_path):
    import pytest
    with pytest.raises(SystemExit, match="MC2_OMNI_OBJECTS"):
        inc.require_omni(None)
    with pytest.raises(SystemExit, match="MC2_OMNI_OBJECTS"):
        inc.require_omni(tmp_path / "absent")
    omni = tmp_path / "objects"
    omni.mkdir()
    with pytest.raises(SystemExit, match="lacks the Omnitech chassis tables"):
        inc.require_omni(omni)
    for name in inc.OMNI_REQUIRED:
        (omni / f"{name}.csv").write_text("x")
    inc.require_omni(omni)


def test_pinned_sums_report_drift_and_ignore_unpinned_names(tmp_path):
    out = tmp_path / "out"
    out.mkdir()
    (out / "SHA256SUMS.txt").write_text("aa11 *mc2-base-pt1.zip\nbb22 *mc2-base-pt2.zip\ncc33 *mc2-campaigns-pt1.zip\n")
    pin = tmp_path / "pin.txt"
    pin.write_text("AA11 *mc2-base-pt1.zip\ndd44 *mc2-campaigns-pt1.zip\n")
    assert inc.check_expected_sums(out, pin) == ["mc2-campaigns-pt1.zip: pinned dd44, cut cc33"]
    pin.write_text("aa11 *mc2-base-pt1.zip\n")
    assert inc.check_expected_sums(out, pin) == []


def test_a_pinned_name_missing_from_the_cut_is_drift_and_an_empty_pin_file_is_refused(tmp_path, monkeypatch, capsys):
    """954: a pinned zip that the cut does not list was skipped, then "pinned sums match" was printed."""
    import pytest
    out, pin = tmp_path / "out", tmp_path / "pin.txt"
    out.mkdir()
    (out / "SHA256SUMS.txt").write_text("aa11 *mc2-base-pt1.zip\n")

    def check(*pins):
        monkeypatch.setattr(sys, "argv", ["release_incremental.py", "check", "--out", str(out), *pins])
        return inc.main()

    pin.write_text("aa11 *mc2-base-pt1.zip\ncc33 *mc2-campaigns-pt1.zip\ndd44 *mc2-campaigns-pt2.zip\n")
    assert inc.check_expected_sums(out, pin) == ["mc2-campaigns-pt1.zip: pinned cc33, missing from the cut's SHA256SUMS.txt",
                                                 "mc2-campaigns-pt2.zip: pinned dd44, missing from the cut's SHA256SUMS.txt"]
    with pytest.raises(SystemExit, match="mc2-campaigns-pt2.zip"):
        check("--expect-stable-sums", str(pin))
    pin.write_text("\n")
    with pytest.raises(SystemExit, match="names no zip"):
        check("--expect-stable-sums", str(pin))
    with pytest.raises(SystemExit):
        check()                                                     # no pin file: nothing would be compared
    assert "match" not in capsys.readouterr().out
    pin.write_text("aa11 *mc2-base-pt1.zip\n")
    assert check("--expect-stable-sums", str(pin)) == 0
    assert "1 pinned sum(s) match" in capsys.readouterr().out


def test_repo_data_changed_since_the_previous_release_is_overlaid_unchanged_is_not_deleted_is_removed(tmp_path):
    import subprocess
    repo, lane = tmp_path / "repo", tmp_path / "lane"

    def git(*args):
        return console_child.run_console(subprocess.check_output,
            ["git", "-C", str(repo), "-c", "user.name=t", "-c", "user.email=t@t", *args])

    (repo / "data/ui").mkdir(parents=True)
    for name, text in (("changed.fit", "old"), ("same.fit", "same"), ("gone.fit", "gone")):
        (repo / "data/ui" / name).write_text(text)
    git("init", "-q")
    git("add", "-A")
    git("commit", "-q", "-m", "prior")
    prior = git("rev-parse", "HEAD").decode("ascii").strip()
    (repo / "data/ui/changed.fit").write_text("new")
    (repo / "data/ui/added.fit").write_text("added")
    (repo / "data/ui/gone.fit").unlink()
    git("add", "-A")
    git("commit", "-q", "-m", "release")
    (lane / "data/ui").mkdir(parents=True)
    for name, text in (("changed.fit", "old"), ("same.fit", "prior-copy"), ("gone.fit", "gone")):
        (lane / "data/ui" / name).write_text(text)
    changed, deleted = inc.repo_data_changes(repo, prior)
    assert changed == ["data/ui/added.fit", "data/ui/changed.fit"] and deleted == ["data/ui/gone.fit"]
    inc.overlay_repo_data(lane, repo, changed, deleted)
    assert (lane / "data/ui/changed.fit").read_text() == "new" and (lane / "data/ui/added.fit").read_text() == "added"
    assert (lane / "data/ui/same.fit").read_text() == "prior-copy"
    assert not (lane / "data/ui/gone.fit").exists()


def test_an_overlaid_file_missing_from_the_worktree_fails_the_cut(tmp_path):
    import pytest
    with pytest.raises(SystemExit):
        inc.overlay_repo_data(tmp_path / "lane", tmp_path / "repo", ["data/x.fit"], [])


def test_the_tree_pack_hook_stages_the_pack_with_the_repo_mapping_and_the_guard_accepts_the_layout(tmp_path):
    import pytest
    pack, repo, lane = tmp_path / "pack", tmp_path / "repo", tmp_path / "lane"
    pack.mkdir()
    (repo / "data/tree_maker").mkdir(parents=True)
    (repo / "data/tree_maker/mapping.json").write_text('{"m": 1}')
    (lane / "data/tree_maker").mkdir(parents=True)
    (lane / "data/tree_maker/stale.glb").write_bytes(b"old")
    with pytest.raises(SystemExit):
        inc.stage_tree_pack(lane, pack, repo)          # no manifest.json: the wrong input must fail, not ship nothing
    for name in ("manifest.json", "models.json", "tm_x_1_l0.glb", "tm_x_1_l0_0.ktx2"):
        (pack / name).write_bytes(name.encode())
    assert inc.stage_tree_pack(lane, pack, repo) == 5
    staged = sorted(p.name for p in (lane / "data/tree_maker").iterdir())
    assert staged == ["manifest.json", "mapping.json", "models.json", "tm_x_1_l0.glb", "tm_x_1_l0_0.ktx2"]
    assert (lane / "data/tree_maker/mapping.json").read_text() == '{"m": 1}'
    import release_asset_guard
    assert not release_asset_guard.tree_payload("data/tree_maker/tm_x_1_l0.glb")   # the pack is not the dropped dev tree models


def test_unrepaired_campaigns_are_reused_byte_for_byte_from_the_previous_release(tmp_path):
    prior, out = tmp_path / "prior", tmp_path / "out"
    prior.mkdir()
    make_zip(prior / "mc2-campaigns-pt1.zip", {"mods/c/mod.json": b"{}"})
    make_zip(prior / "mc2-campaigns-pt2.zip", {"paks/shared-16.mc2pak": b"pak"})
    make_zip(prior / "mc2-base-pt1.zip", {"mc2.exe": b"old"})
    copied = inc.reuse_prior_campaigns(prior, out)
    assert [p.name for p in copied] == ["mc2-campaigns-pt1.zip", "mc2-campaigns-pt2.zip"]
    for path in copied:
        assert path.read_bytes() == (prior / path.name).read_bytes()
    assert not (out / "mc2-base-pt1.zip").exists()


def test_the_tree_maker_pack_is_always_flagged_into_the_last_base_part():
    import release_packer as packer
    assert packer.is_volatile("data/tree_maker/oak/mesh.glb", (packer.TREE_MAKER_GLOB,))
    assert packer.is_volatile("data/tree_maker/mapping.json", (packer.TREE_MAKER_GLOB,))
    assert not packer.is_volatile("data/art/x.tga", (packer.TREE_MAKER_GLOB,))



def test_the_oracle_expects_the_stock_campaign_to_start_with_stock_ai():
    """Owner 12-11: the stock campaign's New Campaign default is vanilla; the oracle demanded Magic Enhanced (lane 711 r2)."""
    import test_release_zip_install as release
    stock = "  186.301 [BRAIN_POLICY] mission=mc2_01 policy=legacy reason=player-stock\n"
    magic = "  186.301 [BRAIN_POLICY] mission=mc2_01 policy=legacy reason=player-smarter-magic-1.45\n"
    assert release.stock_brain_problem("[MENU_READY v1]\n" + stock) is None
    assert "Stock AI" in release.stock_brain_problem("[MENU_READY v1]\n" + magic)
    assert release.stock_brain_problem("") is not None


def _lane_world(tmp_path, missing=()):
    prior, engine = tmp_path / "prior", tmp_path / "engine"
    prior.mkdir()
    (engine / "shaders/vulkan").mkdir(parents=True)
    for name in ("mc2.exe", "crashpad_handler.exe", "mc2res_64.dll", "shaders/vulkan/a.spv"):
        if name not in missing:
            (engine / name).write_bytes(b"current")
    make_zip(prior / "mc2-base-pt1.zip", {"mc2res_64.dll": b"old", "system.cfg": b"old", "shaders/shore_foam.rgba": b"old",
                                          "data/tree_maker/manifest.json": b"old trees"})
    from types import SimpleNamespace
    return SimpleNamespace(prior=prior, engine=engine, lane=tmp_path / "lane", camp=tmp_path / "camp", prior_commit="HEAD",
                           tree_pack=Path("none"))


def test_the_lane_takes_the_resource_dll_system_cfg_and_loose_shader_files_from_this_build(tmp_path, monkeypatch):
    monkeypatch.setattr(inc, "repo_data_changes", lambda *a: ([], []))
    args = _lane_world(tmp_path)
    inc.cmd_lane(args)
    assert (args.lane / "mc2res_64.dll").read_bytes() == b"current"
    assert (args.lane / "system.cfg").read_bytes() == (ROOT / "res/system.cfg").read_bytes()
    for name in ("shore_foam.rgba", "PROVENANCE"):
        assert (args.lane / "shaders" / name).read_bytes() == (ROOT / "shaders" / name).read_bytes()
    assert (args.lane / "shaders/vulkan/a.spv").read_bytes() == b"current"
    assert not any(path.suffix in (".slang", ".frag", ".vert", ".comp", ".glsl") for path in (args.lane / "shaders").rglob("*"))
    assert not (args.lane / "data/tree_maker").exists()       # none: the previous release's trees do not ship either


@pytest.mark.parametrize("name", ["mc2res_64.dll", "crashpad_handler.exe"])
def test_a_missing_build_file_stops_the_lane_with_its_name_before_any_work(tmp_path, name):
    args = _lane_world(tmp_path, missing=(name,))
    with pytest.raises(SystemExit, match=name):
        inc.cmd_lane(args)
    assert not args.lane.exists()


def test_no_tree_pack_choice_stops_the_lane_and_names_the_variable(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_RELEASE_TREE_PACK", raising=False)
    args = _lane_world(tmp_path)
    args.tree_pack = None
    with pytest.raises(SystemExit, match="MC2_RELEASE_TREE_PACK"):
        inc.cmd_lane(args)
    assert not args.lane.exists()
    monkeypatch.setattr(inc, "repo_data_changes", lambda *a: ([], []))
    monkeypatch.setenv("MC2_RELEASE_TREE_PACK", "none")
    inc.cmd_lane(args)
    assert not (args.lane / "data/tree_maker").exists()


def _baked_world(tmp_path, monkeypatch):
    names = ("dirt_D.ktx2", "rock_L.ktx2")
    monkeypatch.setenv("MC2_BAKED_DETAIL_SRC", str(tmp_path / "input"))
    monkeypatch.setattr(inc, "baked_pins", lambda: {f"data/terrain_layers/baked/{n}": hashlib_sha(n.encode()) for n in names})
    (tmp_path / "input").mkdir()
    for name in names:
        (tmp_path / "input" / name).write_bytes(name.encode())
    return tmp_path / "input", tmp_path / "stage"


def test_baked_detail_missing_wrong_and_accepted(tmp_path, monkeypatch):
    source, stage = _baked_world(tmp_path, monkeypatch)
    (source / "rock_L.ktx2").unlink()
    with pytest.raises(SystemExit, match="rock_L.ktx2"):
        inc.stage_baked_detail(stage)
    (source / "rock_L.ktx2").write_bytes(b"wrong")
    with pytest.raises(SystemExit, match="rock_L.ktx2"):
        inc.stage_baked_detail(stage)
    assert not stage.exists()                                  # nothing staged while one file is bad
    (source / "rock_L.ktx2").write_bytes(b"rock_L.ktx2")
    inc.stage_baked_detail(None)
    assert not stage.exists()                                  # the precheck only reads
    assert inc.main(["require-baked", "--stage", str(stage)]) == 0
    assert (stage / "gamedata/data/terrain_layers/baked/dirt_D.ktx2").read_bytes() == b"dirt_D.ktx2"
    assert inc.main(["require-baked", "--data-parent", str(tmp_path / "lane")]) == 0
    assert (tmp_path / "lane/data/terrain_layers/baked/rock_L.ktx2").read_bytes() == b"rock_L.ktx2"
    monkeypatch.delenv("MC2_BAKED_DETAIL_SRC")
    with pytest.raises(SystemExit, match="MC2_BAKED_DETAIL_SRC"):
        inc.main(["require-baked"])


def test_the_baked_pins_are_the_ten_files_of_the_pin_file():
    pins = inc.baked_pins()
    assert len(pins) == 10 and all(rel.startswith("data/terrain_layers/baked/") and len(d) == 64 for rel, d in pins.items())


def test_the_cut_checks_the_tree_choice_and_the_baked_set_before_any_work(tmp_path):
    import subprocess
    from tools.lane_merge import git_bash   # a bare "bash" from a Python child is the WSL launcher, not Git Bash
    script = (ROOT / "scripts/build_release.sh").read_text(encoding="utf-8")
    start = script.index('[ -d "$DEPLOY" ]')
    precheck = script[start:script.index('if [ -n "$PRIOR_ZIPS" ]; then', start)]
    assert script.index("release_incremental.py\" require-baked") > start and precheck.count("\n") < 6
    assert script.index(precheck) < script.index('release_incremental.py" lane') < script.index('cp -r "$DEPLOY/data"')
    assert 'release_incremental.py" require-baked --stage "$STAGE"' in script
    lane_call = script.index('release_incremental.py" require-baked --data-parent "$DEPLOY"')   # the seed plays the lane
    assert script.index('DEPLOY="$LANE_DIR/lane"') < script.index('[ ! -e "$DEPLOY/.deployed_manifest.csv" ]') < lane_call
    assert lane_call < script.index('cp -r "$DEPLOY/data"') < script.index("tools/record_pipeline_seed.py\" --install")
    program = "set -euo pipefail\n" + precheck.replace("py -3 ", '"$PY" ') + "\necho PASSED\n"
    def run(**env):
        env = {**__import__("os").environ, "DEPLOY": str(tmp_path), "REPO": ROOT.as_posix(), "PY": sys.executable, **env}
        return subprocess.run(["bash", "-c", program], executable=git_bash(), capture_output=True, text=True, env=env, **console_child.child_kwargs(redirected=True))  # background-launch: allow Git Bash running the cut's precheck lines; no engine, captured stdio
    result = run(MC2_RELEASE_TREE_PACK="", MC2_BAKED_DETAIL_SRC=str(tmp_path))
    assert result.returncode != 0 and "MC2_RELEASE_TREE_PACK" in result.stderr and "PASSED" not in result.stdout
    result = run(MC2_RELEASE_TREE_PACK="none", MC2_BAKED_DETAIL_SRC=str(tmp_path))
    assert result.returncode != 0 and "dirt_D.ktx2" in result.stderr + result.stdout and "PASSED" not in result.stdout


def test_baked_staging_into_its_own_source_or_a_hardlinked_install_writes_nothing_through(tmp_path, monkeypatch):
    source, _ = _baked_world(tmp_path, monkeypatch)
    lane = tmp_path / "lane"
    baked = lane / "data/terrain_layers/baked"
    baked.mkdir(parents=True)
    for name in ("dirt_D.ktx2", "rock_L.ktx2"):
        (baked / name).write_bytes(name.encode())
    monkeypatch.setenv("MC2_BAKED_DETAIL_SRC", str(baked))
    assert inc.main(["require-baked", "--data-parent", str(lane)]) == 0      # the set is its own source: nothing to copy
    other = tmp_path / "other-install.ktx2"
    other.write_bytes(b"old ground")
    (baked / "rock_L.ktx2").unlink()
    import os
    os.link(other, baked / "rock_L.ktx2")                                     # a hardlinked install holding old bytes
    monkeypatch.setenv("MC2_BAKED_DETAIL_SRC", str(source))
    assert inc.main(["require-baked", "--data-parent", str(lane)]) == 0
    assert (baked / "rock_L.ktx2").read_bytes() == b"rock_L.ktx2"
    assert other.read_bytes() == b"old ground"
