"""deploy_payload.refresh_mc2x_compat: a target whose generated mc2x-compat is older than the recipe rev is rebuilt from the MC2X source;
a missing source or a current/foreign compat is left alone and never fails."""
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import deploy_payload as dp  # noqa: E402


def _root(tmp_path, rev=2):
    root = tmp_path / "src"
    (root / "tools/mc2x_import").mkdir(parents=True)
    (root / "tools/mc2x_import/mc2x_recipe.json").write_text(json.dumps({"rev": rev}))
    return root


def _target(tmp_path, rev, gen="mc2x_import"):
    mod = tmp_path / "install/mods/mc2x-compat"
    mod.mkdir(parents=True)
    (mod / "mc2x_import_report.json").write_text(json.dumps({"generated_by": gen, "recipe_rev": rev}))
    (mod / "old.txt").write_text("old")
    return tmp_path / "install"


def _source(tmp_path):
    src = tmp_path / "mc2x"
    src.mkdir(parents=True)
    (src / "mission.fst").write_text("x")
    return src


def _fake_importer(tmp_path):
    tool = tmp_path / "imp.py"
    tool.write_text(
        "import sys, pathlib\n"
        "d = pathlib.Path(sys.argv[sys.argv.index('--deploy') + 1]) / 'mods/mc2x-compat'\n"
        "(d / 'data/objects').mkdir(parents=True)\n(d / 'data/objects/object2.pak').write_text('n')\n"
        "(d / 'mc2x_import_report.json').write_text('{\"generated_by\": \"mc2x_import\", \"recipe_rev\": 2}')\n")
    return tool


def test_stale_compat_is_rebuilt(tmp_path):
    t = _target(tmp_path, 1)
    assert dp.refresh_mc2x_compat(_root(tmp_path), t, _source(tmp_path), _fake_importer(tmp_path))
    mod = t / "mods/mc2x-compat"
    assert (mod / "data/objects/object2.pak").is_file() and not (mod / "old.txt").exists()
    assert not [p for p in t.iterdir() if p.name.startswith(".mc2x-compat-")]


def test_the_import_ends_before_the_first_write(tmp_path, monkeypatch):
    """The import takes minutes: a deploy that is stopped in it must leave the install whole."""
    monkeypatch.setenv("MC2_LANE_SCRATCH", str(tmp_path / "scratch"))
    t, looks = _target(tmp_path, 1), []

    def first_write():
        imported = list((tmp_path / "scratch").glob("*/mods/mc2x-compat/data/objects/object2.pak"))
        looks.append((len(imported), sorted(p.relative_to(t).as_posix() for p in t.rglob("*") if p.is_file())))
    assert dp.refresh_mc2x_compat(_root(tmp_path), t, _source(tmp_path), _fake_importer(tmp_path), first_write=first_write)
    assert looks == [(1, ["mods/mc2x-compat/mc2x_import_report.json", "mods/mc2x-compat/old.txt"])]
    assert (t / "mods/mc2x-compat/data/objects/object2.pak").is_file() and not list((tmp_path / "scratch").iterdir())


def test_missing_source_is_skipped(tmp_path):
    t = _target(tmp_path, 1)
    assert not dp.refresh_mc2x_compat(_root(tmp_path), t, tmp_path / "nope", _fake_importer(tmp_path))
    assert (t / "mods/mc2x-compat/old.txt").exists()


def test_current_or_foreign_is_untouched(tmp_path):
    root = _root(tmp_path)
    for rev, gen in ((2, "mc2x_import"), (1, "someone")):
        t = _target(tmp_path / f"{rev}{gen}", rev, gen)
        assert not dp.refresh_mc2x_compat(root, t, _source(tmp_path / f"s{rev}{gen}"), _fake_importer(tmp_path))
        assert (t / "mods/mc2x-compat/old.txt").exists()
