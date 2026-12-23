import json
from pathlib import Path
import shutil
import sys
import zipfile
from unittest.mock import patch
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools import import_mechs as importer


def game(root, kind):
    (root / importer.LAYOUTS[kind]).mkdir(parents=True)
    return root.resolve()


def test_incompatible_material_is_rejected_before_building():
    with pytest.raises(RuntimeError, match="Base Metal Roughness.*Values will not be guessed"):
        importer.check_material_defaults({"S": {"MetalRoughness": 0.4}, "V": {}})


def test_material_defaults_extracts_palette_from_player_install(tmp_path):
    def extract(_env, game, kind, request, out, work):
        assert game == tmp_path / "game" and kind == "mw5"
        assert any("ClanMech_PaintedMetal_MTL" in p for p in request["packages"])
        out.mkdir()
        for name, values in [("PaintedMetal_MTL", {"MetalRoughness": .1}),
                             ("ClanMech_PaintedMetal_MTL", {m + " " + f: .7 for m in
                              ("Base Metal", "Gun Metal", "Black Metal", "Steel", "Aluminum", "Matte", "Anodized", "Sensor")
                              for f in ("Roughness", "Metallic")})]:
            params = {"RuntimeEntries": {"ParameterInfos": [{"Name": k} for k in values]},
                      "ScalarValues": list(values.values()), "RuntimeEntries[1]": {"ParameterInfos": []}, "VectorValues": []}
            (out / (name + ".exports.json")).write_text(json.dumps([
                {"Properties": {"CachedExpressionData": {"Parameters": params}}}]))
    env = {}
    with patch.object(importer, "extract", side_effect=extract):
        importer.material_defaults(env, tmp_path / "game", tmp_path)
    result = json.loads(Path(env["MW5_MATERIAL_DEFAULTS"]).read_text())
    assert result["S"]["Base Metal Roughness"] == .7
    assert result["S"]["MetalRoughness"] == .1


def test_clans_without_mapping_skips_without_launching(tmp_path):
    with patch.object(importer, "extract") as extract:
        report = []
        importer.clans(tmp_path, tmp_path, {}, [(Path("r.json"), {"family": "timberwolf"})], report)
    extract.assert_not_called()
    assert report[0][2] == "SKIP" and "MW5_USMAP" in report[0][3]


def test_mw5_native_normal_provenance_does_not_require_a_bt_dump(tmp_path):
    package = {"chassisId": "mw5:archer", "featureBits": ["HAS_NORMAL"], "materials": {
        "albedo": {"ktx2": "alb.ktx2"}, "normal": {"ktx2": "nrm.ktx2", "container": "bc7",
        "logicalFormat": "linear-normal-xyz", "source": "native:Archer_Body_NRM"}}}
    path = tmp_path / "archer.package.json"
    path.write_text(json.dumps(package))
    for name in ("alb.ktx2", "nrm.ktx2"):
        (tmp_path / name).touch()
    command = [sys.executable, importer.ROOT / "tools/bt2018_import/check_mech_packages.py",
               "--deploy", tmp_path, "--dump", tmp_path]
    importer.run(command, tmp_path / "check.log")
    package["chassisId"] = "bt2018:archer"
    path.write_text(json.dumps(package))
    with pytest.raises(RuntimeError):
        importer.run(command, tmp_path / "check-bt.log")


def test_preflight_checks_optional_workstation_wrapper_dependency(tmp_path):
    with patch.object(importer, "tool", return_value=None), \
         patch.object(importer.shutil, "which", return_value=None), \
         patch.object(importer.Path, "is_file", return_value=True), \
         patch.object(importer.importlib.util, "find_spec", side_effect=lambda name: None if name == "psutil" else True):
        _, errors = importer.preflight({"mw5": tmp_path, "bt": tmp_path}, tmp_path)
    assert any("pip install psutil" in e for e in errors["mw5"])
    assert not any("psutil" in e for e in errors["bt"])


def test_report_excludes_roster_metadata(tmp_path, monkeypatch, capsys):
    install = tmp_path / "install"
    (install / "data").mkdir(parents=True)
    monkeypatch.setenv("TEMP", str(tmp_path))
    with patch.object(importer, "detect", return_value={"bt": tmp_path / "game"}), \
         patch.object(importer, "preflight", return_value=({}, {"bt": ["missing export"]})):
        assert importer.main(["--install", str(install)]) == 1
    output = capsys.readouterr().out
    assert "FAIL    BattleTech     archer         missing export" in output
    assert "_policy" not in output
    assert "_source" not in output


def test_report_routes_clan_recipe_to_clans_only(tmp_path, monkeypatch, capsys):
    install = tmp_path / "install"
    (install / "data").mkdir(parents=True)
    monkeypatch.setenv("TEMP", str(tmp_path))
    with patch.object(importer, "detect", return_value={"mw5": tmp_path / "mercs", "clans": tmp_path / "clans"}), \
         patch.object(importer, "preflight", return_value=({}, {"mw5": ["missing tool"], "clans": ["missing tool"]})):
        assert importer.main(["--install", str(install)]) == 1
    output = capsys.readouterr().out
    assert "FAIL    MW5 Clans      timberwolf" in output
    assert "MechWarrior 5  timberwolf" not in output
    assert "FAIL    MechWarrior 5  atlas" in output
    assert "MW5 Clans      atlas" not in output


def test_detect_steam_libraries_epic_and_common(tmp_path):
    steam, library, epic, common = [tmp_path / n for n in ("steam", "library", "epic", "games")]
    (steam / "steamapps").mkdir(parents=True)
    (steam / "steamapps/libraryfolders.vdf").write_text(
        '"libraryfolders" { "1" { "path" "' + str(library).replace("\\", "\\\\") + '" } }')
    mercs = game(library / "steamapps/common/Mercs", "mw5")
    (library / "steamapps/appmanifest_784080.acf").write_text('"AppState" { "installdir" "Mercs" }')
    clans = game(tmp_path / "Clans", "clans")
    epic.mkdir()
    (epic / "bad.item").write_text("broken metadata")
    (epic / "clans.item").write_text(json.dumps({"InstallLocation": str(clans)}))
    bt = game(common / "BATTLETECH", "bt")
    assert importer.detect([steam], epic, [common]) == {"mw5": mercs, "clans": clans, "bt": bt}


def test_detection_does_not_accept_named_but_missing_game(tmp_path):
    (tmp_path / "games/MechWarrior 5 Clans").mkdir(parents=True)
    assert importer.detect([], tmp_path / "missing", [tmp_path / "games"]) == {}


def test_preflight_reports_all_missing_tools_without_launching(tmp_path):
    with patch.object(importer, "tool", return_value=None), \
         patch.object(importer.shutil, "which", return_value=None), \
         patch.object(importer.importlib.util, "find_spec", return_value=None), \
         patch.object(importer, "run") as run:
        _, errors = importer.preflight({"mw5": tmp_path, "clans": tmp_path, "bt": tmp_path}, tmp_path)
    assert any(".NET 8 SDK" in e for e in errors["clans"])
    assert any("KTX-Software" in e for e in errors["mw5"])
    assert any("UE Viewer (MIT)" in e for e in errors["mw5"])
    assert any("requirements.txt" in e for e in errors["bt"])
    assert not any("UE Viewer" in e for e in errors["bt"])
    run.assert_not_called()


def test_build_failure_is_reported_for_each_unreal_game(tmp_path):
    def fail(cmd, *_args, **_kwargs):
        if cmd[0] == "dotnet":
            raise RuntimeError("NuGet restore unavailable")
    with patch.object(importer, "tool", return_value="ktx.exe"), \
         patch.object(importer, "ktx_tool", return_value=("ktx.exe", "v4.4.2")), \
         patch.object(importer, "dotnet_sdk", return_value="dotnet"), \
         patch.object(importer, "unitypy_version", return_value=("1", "1")), \
         patch.object(importer.importlib.util, "find_spec", return_value=True), \
         patch.object(importer, "run", side_effect=fail):
        _, errors = importer.preflight({"mw5": tmp_path, "clans": tmp_path, "bt": tmp_path}, tmp_path)
    assert any("NuGet restore" in e for e in errors["mw5"])
    assert any("NuGet restore" in e for e in errors["clans"])
    assert errors["bt"] == []


def test_mw5extract_restores_from_the_shipped_lock_file_and_never_rewrites_it(tmp_path):
    with patch.object(importer, "ktx_tool", return_value=(None, None)), \
         patch.object(importer, "dotnet_sdk", return_value="dotnet"), \
         patch.object(importer, "unitypy_version", return_value=("1", "1")), \
         patch.object(importer.importlib.util, "find_spec", return_value=True), \
         patch.object(importer, "tool", return_value="x.exe"), \
         patch.object(importer, "run") as run:
        importer.preflight({"mw5": tmp_path}, tmp_path)
    build = [c.args[0] for c in run.call_args_list if c.args[0][:2] == ["dotnet", "build"]]
    assert len(build) == 1 and "-p:RestoreLockedMode=true" in build[0]


def test_mercs_continues_after_failure_and_publishes_only_validated_pack(tmp_path):
    stage = tmp_path / "base/mods/mw5_mechs"
    stage.mkdir(parents=True)
    calls = []
    def build(cmd, *_args, **_kwargs):
        name = str(cmd[cmd.index("--recipe") + 1])
        calls.append(name)
        stage.mkdir(parents=True, exist_ok=True)
        (stage / "mod.json").write_text(name)
        if name == "bad.json":
            raise RuntimeError("missing game asset")
    with patch.object(importer, "material_defaults"), patch.object(importer, "base_install"), \
         patch.object(importer, "run", side_effect=build), patch.object(importer, "validate") as validate:
        report = []
        importer.mercs(tmp_path / "game", tmp_path / "install", tmp_path, {},
                       [(Path(n + ".json"), {"family": n}) for n in ("bad", "good")]
                       + [(Path("clan.json"), {"family": "timberwolf", "game": "clans"})], report)
    assert calls == ["bad.json", "good.json"]
    assert [row[2] for row in report] == ["FAIL", "PASS"]
    validate.assert_called_once()
    assert (tmp_path / "install/mods/mw5_mechs/mod.json").read_text() == "good.json"


@pytest.mark.parametrize("cross_volume", [False, True])
def test_base_install_stages_data_and_fsts(tmp_path, cross_volume):
    install, stage = tmp_path / "install", tmp_path / "stage"
    (install / "data/nested").mkdir(parents=True)
    files = {"data/nested/base.fit": b"base data", "objects.fst": b"archive"}
    for rel, content in files.items():
        (install / rel).write_bytes(content)
    with patch.object(importer.os, "link", side_effect=OSError("different volumes")
                      if cross_volume else importer.os.link) as link:
        importer.base_install(install, stage)
    assert link.call_count == len(files)
    for rel, content in files.items():
        assert (stage / rel).read_bytes() == (install / rel).read_bytes() == content
        assert (stage / rel).samefile(install / rel) is not cross_volume


def test_bt_only_rebuild_keeps_other_chassis_and_matching_strings(tmp_path):
    import re
    from tools.bt2018_mechs import compile as compiler

    install = tmp_path / "install"
    target = install / "mods/bt2018_mechs"
    def convert(_bundle, name, conv, _dump):
        (conv / (name + ".glb")).touch()
        return {"btname": name}
    def build(cmd, *_args):
        if Path(cmd[1]).name != "build_pack.py":
            return
        pack = Path(cmd[cmd.index("--out") + 1])
        (pack / "content").mkdir(parents=True)
        (pack / "data/objects").mkdir(parents=True)
        (pack / "data/defs/text/en_us").mkdir(parents=True)
        profiles = [{"family": n, "stem": "bt2018_" + n, "name": n.title(), "details": n + " details"}
                    for n in sorted(cmd[cmd.index("--only") + 1].split(","))]
        (pack / "data/defs/text/en_us/bt2018_mechs.fit").write_text(compiler.emit_strings(profiles))
        for i, profile in enumerate(profiles):
            n = profile["family"]
            (pack / f"content/{n}.profile.json").write_text(json.dumps(profile))
            ids = compiler.string_ids(profile, i)
            (pack / f"data/objects/bt2018_{n}.csv").write_text(
                f"DescIndex,{ids['name']},unchanged\nAbbrIndex,{ids['details']},unchanged\n")
            (pack / (n + ".glb")).write_text(str(cmd[cmd.index("--conversions") + 1]))
        metadata = {k: {} for k in ("generated", "assets", "stock_references_unmodified", "native_clip_counts", "clip_manifest")}
        metadata["profiles"] = {p["family"]: p["name"] for p in profiles}
        (pack / "content/report.json").write_text(json.dumps(metadata))
    with patch("tools.bt2018_import.convert_all_bt2018.convert_bundle", side_effect=convert), \
         patch.object(importer, "run", side_effect=build), patch.object(importer, "validate") as validate:
        for i, names in enumerate((["atlas", "warhammer"], ["archer", "atlas"])):
            work = tmp_path / str(i)
            work.mkdir()
            report = []
            importer.battletech(tmp_path / "game", install, work, {"KTX": "ktx"}, names, report)
            assert all(row[2] == "PASS" for row in report)
            strings = {int(sid): text for text, sid in re.findall(
                r'text = "([^"]*)"\s+legacyId = (\d+)', (target / "data/defs/text/en_us/bt2018_mechs.fit").read_text())}
            expected = {"atlas", "warhammer"} | set(names)
            assert {p.stem.removeprefix("bt2018_") for p in (target / "data/objects").glob("*.csv")} == expected
            for n in expected:
                csv = (target / f"data/objects/bt2018_{n}.csv").read_text()
                ids = [int(s) for s in re.findall(r"Index,(\d+),unchanged", csv)]
                assert [strings[s] for s in ids] == [n.title(), n + " details"]
            assert len(strings) == 2 * len(expected)
        assert (target / "warhammer.glb").read_text() == str(tmp_path / "0/conversions")
        assert (target / "atlas.glb").read_text() == str(tmp_path / "1/conversions")
        metadata = json.loads((target / "content/report.json").read_text())
        assert set(metadata["profiles"]) == expected
        from tools.bt2018_mechs.build_pack import sha256
        assert all(sha256(target / rel) == digest for rel, digest in metadata["generated"].items())
        assert validate.call_count == 2
        before = {p.relative_to(target): p.read_bytes() for p in target.rglob("*") if p.is_file()}
        validate.side_effect = RuntimeError("invalid package")
        work = tmp_path / "bad"
        work.mkdir()
        report = []
        importer.battletech(tmp_path / "game", install, work, {"KTX": "ktx"}, ["atlas"], report)
        assert report == [("bt", "atlas", "FAIL", "invalid package")]
        assert {p.relative_to(target): p.read_bytes() for p in target.rglob("*") if p.is_file()} == before


def test_one_broken_bt_mech_does_not_stop_the_others(tmp_path):
    def convert(_bundle, name, conv, _dump):
        (conv / (name + ".glb")).touch()
        return {"btname": name}
    def build(cmd, *_args):
        if Path(cmd[1]).name == "build_pack.py" and "bad" in cmd[cmd.index("--only") + 1].split(","):
            raise RuntimeError("bad: missing clip")
        if Path(cmd[1]).name == "build_pack.py":
            Path(cmd[cmd.index("--out") + 1]).mkdir(parents=True)
    published = []
    with patch("tools.bt2018_import.convert_all_bt2018.convert_bundle", side_effect=convert), \
         patch.object(importer, "run", side_effect=build), patch.object(importer, "validate"), \
         patch("tools.bt2018_mechs.build_pack.swap_dir", side_effect=lambda stage, target: published.append(stage)):
        report = []
        importer.battletech(tmp_path / "game", tmp_path / "install", tmp_path, {"KTX": "ktx"}, ["archer", "bad", "zeus"], report)
    assert sorted(row[:3] for row in report) == [("bt", "archer", "PASS"), ("bt", "bad", "FAIL"), ("bt", "zeus", "PASS")]
    assert "missing clip" in {r[1]: r[3] for r in report}["bad"]
    assert len(published) == 2   # archer and zeus, each on its own after the batch failed


def test_the_tool_may_sit_in_the_install_but_never_writes_into_a_game_or_itself(tmp_path):
    install, game, work = tmp_path / "mc2", tmp_path / "BATTLETECH", tmp_path / "temp/work"
    with patch.object(importer, "ROOT", install / "modkit"):
        assert importer.separation_error(install, work, {"bt": game}) is None
        assert "must be separate" in importer.separation_error(install, work, {"bt": install / "BATTLETECH"})
        assert "must be separate" in importer.separation_error(game / "mc2", work, {"bt": game})
        assert "must be separate" in importer.separation_error(install, game / "temp", {"bt": game})
        assert "must be separate" in importer.separation_error(install, work, {"bt": install / "modkit/BATTLETECH"})
        assert "outside the tool folder" in importer.separation_error(install, install / "modkit/temp", {"bt": game})
    with patch.object(importer, "ROOT", install / "mods/kit"):
        assert "outside the tool folder" in importer.separation_error(install, work, {"bt": game})


def kit_install(tmp_path, monkeypatch):
    install = tmp_path / "mc2"
    (install / "data").mkdir(parents=True)
    game(tmp_path / "BATTLETECH", "bt")
    monkeypatch.setenv("TEMP", str(tmp_path))
    kit = install / "modkit"
    shutil.copytree(importer.ROOT / "tools/bt2018_mechs/data", kit / "tools/bt2018_mechs/data")
    (kit / "tools/mw5_mechs/recipes").mkdir(parents=True)
    for line in (importer.ROOT / "scripts/release_modkit_files.txt").read_text().splitlines():
        if line.startswith("tools/mw5_mechs/recipes/"):
            shutil.copy(importer.ROOT / line, kit / "tools/mw5_mechs/recipes")
    return install, tmp_path / "BATTLETECH", kit


def test_main_runs_from_the_modkit_inside_the_install(tmp_path, monkeypatch):
    install, bt, kit = kit_install(tmp_path, monkeypatch)
    with patch.object(importer, "ROOT", kit), patch.object(importer, "detect") as detect, \
         patch.object(importer, "preflight", return_value=({}, {"bt": []})), \
         patch.object(importer, "battletech", side_effect=lambda *a: a[5].append(("bt", "atlas", "PASS", "log"))) as battletech:
        assert importer.main(["--install", str(install), "--bt", str(bt), "--only", "atlas"]) == 0
    detect.assert_not_called()   # a named game folder: no other folder is searched
    assert battletech.call_args.args[4] == ["atlas"]


def test_the_kit_without_the_marauder_recipe_offers_no_weaponless_marauder(tmp_path, monkeypatch, capsys):
    install, bt, kit = kit_install(tmp_path, monkeypatch)
    with patch.object(importer, "ROOT", kit), patch.object(importer, "preflight", return_value=({}, {"bt": []})),          patch.object(importer, "battletech") as battletech:
        assert importer.main(["--install", str(install), "--bt", str(bt), "--only", "marauder"]) == 1
    battletech.assert_not_called()
    line = capsys.readouterr().out.splitlines()[-1]
    assert line.startswith("FAIL") and "marauder" in line and "not in this kit's BattleTech list" in line
    assert "no MechWarrior 5 found: pass --mw5" in line
    with patch.object(importer, "preflight", return_value=({}, {"bt": []})), \
         patch.object(importer, "battletech") as battletech:
        importer.main(["--install", str(install), "--bt", str(bt), "--only", "marauder"])
    assert battletech.call_args.args[4] == ["marauder"]   # the source checkout keeps its reviewed recipe


def test_only_a_mech_of_a_game_not_found_gets_a_fail_line_and_a_nonzero_exit(tmp_path, monkeypatch, capsys):
    install, bt, kit = kit_install(tmp_path, monkeypatch)
    with patch.object(importer, "ROOT", kit), patch.object(importer, "preflight", return_value=({}, {"bt": []})),          patch.object(importer, "battletech") as battletech:
        assert importer.main(["--install", str(install), "--bt", str(bt), "--only", "madcat"]) == 1
    battletech.assert_not_called()
    out = capsys.readouterr().out
    assert "FAIL    MechWarrior 5  madcat         no MechWarrior 5 found: pass --mw5 <game folder>" in out
    assert "Turn the packs on" not in out


def test_check_says_not_ready_on_a_python_older_than_314(tmp_path, capsys):
    with patch.object(importer, "tool", return_value="x.exe"), \
         patch.object(importer, "ktx_tool", return_value=("x.exe", "v4.4.2")), patch.object(importer, "dotnet_sdk", return_value="dotnet"), \
         patch.object(importer, "unitypy_version", return_value=("1", "1")), \
         patch.object(importer.importlib.util, "find_spec", return_value=True), \
         patch.object(importer.sys, "version_info", (3, 13, 9, "final", 0)), \
         patch.object(importer.platform, "python_version", return_value="3.13.9"):
        assert importer.check({"bt": tmp_path / "bt"}) == 1
    out = capsys.readouterr().out
    assert "MISSING  Python 3.14 or newer" in out and "this is 3.13.9" in out and "Not ready" in out


SDK8, SDK10 = "8.0.404 [C:\\dotnet\\sdk]\n", "10.0.100 [C:\\dotnet\\sdk]\n"
RUNTIME8, RUNTIME10 = "Microsoft.NETCore.App 8.0.11 [C:\\dotnet\\shared]\n", "Microsoft.NETCore.App 10.0.0 [C:\\dotnet\\shared]\n"


def dotnet_lists(sdks, runtimes):
    return lambda cmd, **_: type("Run", (), {"stdout": sdks if cmd[1] == "--list-sdks" else runtimes})


@pytest.mark.parametrize("sdks,runtimes", [("", RUNTIME8), ("6.0.428 [C:\\dotnet\\sdk]\n7.0.410 [C:\\dotnet\\sdk]\n", ""),
                                           (SDK10, RUNTIME10)])   # runtime only; too old; 10 builds net8.0 but cannot run it
def test_check_wants_a_dotnet_8_sdk_and_the_pinned_unitypy_not_just_their_names(tmp_path, capsys, sdks, runtimes):
    with patch.object(importer, "tool", return_value="x.exe"), \
         patch.object(importer, "ktx_tool", return_value=("x.exe", "v4.4.2")), patch.object(importer.shutil, "which", return_value="dotnet"), \
         patch.object(importer.subprocess, "run", side_effect=dotnet_lists(sdks, runtimes)) as run, \
         patch.object(importer.importlib.util, "find_spec", return_value=True), \
         patch.object(importer.importlib.metadata, "version", return_value="1.10.0"):
        assert importer.check({"bt": tmp_path / "bt", "mw5": tmp_path / "mw5"}) == 1
    out = capsys.readouterr().out
    assert [c.args[0] for c in run.call_args_list] == [["dotnet", "--list-sdks"], ["dotnet", "--list-runtimes"]]
    assert "MISSING  .NET 8 SDK (dotnet)" in out and "Not ready" in out
    assert "MISSING  Python package UnityPy 1.25.4" in out and "this Python has UnityPy 1.10.0" in out


@pytest.mark.parametrize("sdks,runtimes", [(SDK8, RUNTIME8), (SDK10, RUNTIME10 + RUNTIME8)])
def test_a_dotnet_that_builds_and_runs_net8_is_found(sdks, runtimes):
    with patch.object(importer.shutil, "which", return_value="dotnet"), \
         patch.object(importer.subprocess, "run", side_effect=dotnet_lists(sdks, runtimes)):
        assert importer.dotnet_sdk() == "dotnet"


@pytest.mark.parametrize("reply", ["ktx version: v4.3.2\n", ""])   # a ktx before --assign-tf; a KTX file that does not run
def test_check_wants_a_ktx_that_has_the_options_the_cookers_pass(tmp_path, capsys, reply):
    with patch.object(importer, "tool", return_value="ktx.exe"), \
         patch.object(importer.subprocess, "run", return_value=type("Run", (), {"stdout": reply})), \
         patch.object(importer, "unitypy_version", return_value=("1", "1")), \
         patch.object(importer.importlib.util, "find_spec", return_value=True):
        assert importer.check({"bt": tmp_path / "bt"}) == 1
    out = capsys.readouterr().out
    assert "MISSING  KTX-Software 4.4+ (ktx)" in out and "Not ready" in out
    assert ("(this ktx is v4.3.2)" in out) == bool(reply)
    with patch.object(importer, "tool", return_value="ktx.exe"), \
         patch.object(importer.subprocess, "run", return_value=type("Run", (), {"stdout": "ktx version: v4.4.2\n"})):
        assert importer.ktx_tool() == ("ktx.exe", "v4.4.2")


def test_check_names_every_missing_piece_in_one_run(tmp_path, capsys):
    with patch.object(importer, "tool", return_value=None), \
         patch.object(importer.shutil, "which", return_value=None), \
         patch.object(importer.importlib.util, "find_spec", return_value=None), \
         patch.object(importer, "run") as run:
        assert importer.check({"bt": tmp_path / "bt", "mw5": tmp_path / "mw5"}) == 1
        missing = capsys.readouterr().out
        assert importer.check({}) == 1
        no_games = capsys.readouterr().out
    run.assert_not_called()
    for piece in ("pip install numpy", "pip install scipy", "pip install Pillow", "pip install pygltflib",
                  "requirements.txt", "KTX-Software", "UE Viewer", ".NET 8 SDK"):
        assert piece in missing, piece
    assert "Clans" not in missing and "Not ready" in missing
    assert "missing  BattleTech" in no_games and "pass --bt" in no_games and "pass --mw5" in no_games
    with patch.object(importer, "tool", return_value="x.exe"), \
         patch.object(importer, "ktx_tool", return_value=("x.exe", "v4.4.2")), patch.object(importer, "dotnet_sdk", return_value="dotnet"), \
         patch.object(importer, "unitypy_version", return_value=("1.25.4", "1.25.4")), \
         patch.object(importer.importlib.util, "find_spec", return_value=True):
        assert importer.check({"bt": tmp_path / "bt"}) == 0
    assert "MISSING" not in capsys.readouterr().out


def test_a_folder_the_search_may_not_read_is_passed_over(tmp_path, monkeypatch):
    locked, games = tmp_path / "C/Games", tmp_path / "H/Games"
    bt = game(games / "BATTLETECH", "bt")
    locked.mkdir(parents=True)
    epic = tmp_path / "Manifests"
    epic.mkdir()
    (epic / "locked.item").write_text("{}")
    iterdir, read_text = Path.iterdir, Path.read_text

    def deny(path, *a, **k):
        if path in (locked, epic / "locked.item"):
            raise PermissionError(13, "Access is denied", str(path))
        return (iterdir if not a and not k and path.is_dir() else read_text)(path, *a, **k)
    monkeypatch.setattr(Path, "iterdir", deny)
    monkeypatch.setattr(Path, "read_text", deny)
    assert importer.detect([], epic, [locked, games]) == {"bt": bt}


def test_detect_looks_in_game_folders_on_any_drive(tmp_path, monkeypatch):
    drives = [tmp_path / "C", tmp_path / "H", tmp_path / "Q"]
    bt = game(drives[1] / "GOG Games/BATTLETECH", "bt")
    mercs = game(drives[2] / "SteamLibrary/steamapps/common/MechWarrior 5 Mercenaries", "mw5")
    assert importer.detect([], tmp_path / "none", importer.common_roots(drives)) == {"bt": bt, "mw5": mercs}
    monkeypatch.delenv("MC2_IMPORT_SKIP_DRIVES", raising=False)
    assert importer.allowed(Path("I:/Games")) and importer.drives()
    monkeypatch.setenv("MC2_IMPORT_SKIP_DRIVES", "i, J:")
    assert not importer.allowed(Path("I:/Games")) and not importer.allowed(Path("j:/x")) and importer.allowed(Path("H:/x"))


def test_a_pack_without_the_personal_use_note_gets_it(tmp_path):
    mod = tmp_path / "mod.json"
    mod.write_text(json.dumps({"id": "bt2018_mechs", "name": "BT mechs", "description": "Imported."}))
    importer.mark_personal_use(mod)
    data = json.loads(mod.read_text())
    assert data["name"] == "BT mechs (personal use)" and data["description"].endswith(importer.PERSONAL_USE)
    before = mod.read_text()
    importer.mark_personal_use(mod)
    assert mod.read_text() == before
    mod.write_text(json.dumps({"id": "mw5_mechs", "name": "MW5 mechs (personal use)", "description": "Not for redistribution."}))
    importer.mark_personal_use(mod)   # the packs' own text: the note is added once
    assert json.loads(mod.read_text())["description"] == "Not for redistribution. " + importer.PERSONAL_USE


def test_a_released_install_is_read_from_its_stock_pak(tmp_path):
    from tools.mc2x_import import fst
    from tools import list_free_ordinals
    install, stage = tmp_path / "install", tmp_path / "stage"
    (install / "paks").mkdir(parents=True)
    (install / "data").mkdir()
    with zipfile.ZipFile(install / "paks/stock.mc2pak", "w", zipfile.ZIP_ZSTANDARD) as z:
        z.writestr("data/objects/compbas.csv", "1,LaserWeapon\n")
        z.writestr("data/objects/atlas.csv", "BaseChassisInfo\n")
        z.writestr("data/art/blip.tga.ktx2", "x")
        z.writestr("mc2pak.aliases", "data/objects/atlas2.csv\tdata/objects/atlas.csv\tmisc.fst\n")
    keep = lambda n: n.startswith("data/objects/")
    assert dict(fst.install_files(str(install), keep)) == {"data/objects/compbas.csv": b"1,LaserWeapon\n",
                                                           "data/objects/atlas.csv": b"BaseChassisInfo\n",
                                                           "data/objects/atlas2.csv": b"BaseChassisInfo\n"}
    assert list_free_ordinals.load_csv_bytes(str(install)) == b"1,LaserWeapon\n"
    importer.base_install(install, stage)
    assert (stage / "paks/stock.mc2pak").samefile(install / "paks/stock.mc2pak")
    assert dict(fst.install_files(str(stage), keep)) == dict(fst.install_files(str(install), keep))
