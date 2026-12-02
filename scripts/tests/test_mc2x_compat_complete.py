"""mc2x-compat carries what MC2X single missions expect (ABL core with the wmxid/wxmCode eternals, brains, pilots), the
importer is idempotent and rebuilds an older recipe revision, and mod.json-only packs validate."""
import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools" / "mc2x_import"))   # the script, not the package of the same name
import mc2x_import  # noqa: E402
import manifest  # noqa: E402
import validate_mod_package  # noqa: E402


def _recipe():
    return json.loads((ROOT / "tools" / "mc2x_import" / "mc2x_recipe.json").read_text(encoding="utf-8"))


def test_compat_recipe_ships_the_shared_r70_pieces():
    recipe = _recipe()
    targets = {e["t"] for e in recipe["mods"]["mc2x-compat"]}
    assert recipe["rev"] >= 2
    assert "data/missions/mc2xcore.abx" in targets          # declares wmxid, wxmCode, noAttackCode as eternals
    assert {"data/missions/sndconst.abi", "data/missions/misconst.abi",
            "data/missions/warriors/mc2xattack.abl", "data/missions/warriors/dredattack01.abl"} <= targets
    assert sum(t.startswith("data/missions/warriors/pmw") for t in targets) >= 116


def _args(tmp_path, force=False):
    src = tmp_path / "src"
    src.mkdir(exist_ok=True)
    return argparse.Namespace(source=str(src), deploy=str(tmp_path / "dep"), force=force)


def _installed(tmp_path, rev, fp):
    for m in ("mc2x-compat", "cveg"):
        d = tmp_path / "dep" / "mods" / m
        d.mkdir(parents=True, exist_ok=True)
        marker = {"generated_by": "mc2x_import", "source_fingerprint": fp}
        if rev is not None:
            marker["recipe_rev"] = rev
        (d / "mc2x_import_report.json").write_text(json.dumps(marker))


def test_reimport_is_a_noop_until_the_recipe_or_source_changes(tmp_path):
    args = _args(tmp_path)
    fp = manifest.source_fingerprint(args.source)
    recipe = {"rev": 2}
    assert mc2x_import._guard(args, recipe) is None                      # nothing installed: build
    _installed(tmp_path, 2, fp)
    assert mc2x_import._guard(args, recipe) == 0                         # same source and rev: idempotent skip
    assert mc2x_import._guard(_args(tmp_path, force=True), recipe) is None
    _installed(tmp_path, None, fp)                                       # built before recipe revisions existed
    assert mc2x_import._guard(args, recipe) is None                      # stale rev rebuilds without --force
    _installed(tmp_path, 2, "other-source")
    assert mc2x_import._guard(args, recipe) == 4                         # different source needs --force


def test_stale_recipe_cannot_replace_another_source(tmp_path):
    args = _args(tmp_path)
    _installed(tmp_path, 1, manifest.source_fingerprint(args.source))
    marker = tmp_path / "dep/mods/cveg/mc2x_import_report.json"
    changed = dict(json.loads(marker.read_text()), source_fingerprint="other-source")
    marker.write_text(json.dumps(changed))
    assert mc2x_import._guard(args, {"rev": 2}) == 4
    assert json.loads(marker.read_text()) == changed


def test_wrapper_checks_stale_compat_before_matching_campaign_skip(tmp_path, monkeypatch):
    from tools.mc2_import import import_tool

    deploy = tmp_path / "dep"
    _installed(tmp_path, 1, "same")
    compat = deploy / "mods/mc2x-compat"
    (compat / "data").mkdir()
    for action, targets, dependency in (
        ("transfer", ["cveg"], "mc2x-compat"),
        ("mc2x_import", ["mc2x-compat", "cveg"], None),
    ):
        monkeypatch.setattr(import_tool, "classify", lambda _: {
            "kind": action, "action": action, "source_fingerprint": "same",
            "needs_compat": dependency, "warnings": [],
        })
        monkeypatch.setattr(import_tool, "_plan", lambda *_: [
            {"tool": action, "args": [], "targets": targets},
        ])
        marker = deploy / "mods/cveg/mc2x_import_report.json"
        marker.write_text(json.dumps({"generated_by": "import_tool", "source_fingerprint": "same"}))
        def build(_step, _args):
            stage = next((deploy / "mods").glob(".import-staging-*"))
            for target in targets:
                folder = stage / "mods" / target
                (folder / "data").mkdir(parents=True)
                (folder / marker.name).write_text(json.dumps({"recipe_rev": 2}))
            return 0

        monkeypatch.setattr(import_tool, "_run_step", build)
        result = import_tool.cmd_auto(str(tmp_path), str(deploy))
        if dependency:
            assert result["status"] == "skipped"
            assert any("outdated" in warning for warning in result["warnings"])
        else:
            assert result["status"] == "ok"
            assert json.loads((compat / marker.name).read_text())["recipe_rev"] == 2


def test_mod_json_only_pack_validates(tmp_path, capsys):
    pack = tmp_path / "Mission_One"
    (pack / "data" / "missions").mkdir(parents=True)
    (pack / "data" / "missions" / "one.fit").write_text("x")
    (pack / "mod.json").write_text(json.dumps({"id": "Mission_One", "dependencies": ["mc2x-compat"]}))
    assert validate_mod_package.main([str(pack)]) == 0
    assert "LEGACY" in capsys.readouterr().out
    (pack / "mod.json").write_text(json.dumps({"dependencies": "mc2x-compat"}))
    assert validate_mod_package.main([str(pack)]) == 1
