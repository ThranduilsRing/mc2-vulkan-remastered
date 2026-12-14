"""Destructive tooling guards: a user-supplied output dir is not deleted unless the tool owns it."""
import importlib.util
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools"))
import safe_rmtree as srm  # noqa: E402


def load(name, rel):
    spec = importlib.util.spec_from_file_location(name, ROOT / rel)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def populated(tmp_path, name="work"):
    d = tmp_path / "a" / name
    d.mkdir(parents=True)
    (d / "precious.txt").write_text("x")
    return d


def test_unmarked_populated_dir_is_kept(tmp_path):
    d = populated(tmp_path)
    with pytest.raises(srm.RefusedDelete):
        srm.safe_rmtree(d)
    assert (d / "precious.txt").exists()


def test_marked_or_forced_dir_is_deleted(tmp_path):
    d = populated(tmp_path)
    srm.mark(d)
    srm.safe_rmtree(d)
    assert not d.exists()
    d = populated(tmp_path, "other")
    srm.safe_rmtree(d, force=True)
    assert not d.exists()


def test_accept_name_counts_as_marker(tmp_path):
    d = populated(tmp_path)
    (d / "mod.json").write_text("{}")
    srm.safe_rmtree(d, accept=("mod.json",))
    assert not d.exists()


def test_root_like_cwd_ancestor_and_git_refused(tmp_path, monkeypatch):
    for bad in (Path(tmp_path.anchor), Path(tmp_path.anchor) / "Games", Path.home(), ROOT, ROOT.parent):
        with pytest.raises(srm.RefusedDelete):
            srm.check(bad, force=True)
    inner = tmp_path / "a" / "b"
    inner.mkdir(parents=True)
    monkeypatch.chdir(inner)
    with pytest.raises(srm.RefusedDelete):
        srm.check(tmp_path / "a", force=True)
    with pytest.raises(srm.RefusedDelete):
        srm.check(".", force=True)
    repo = tmp_path / "x" / "repo"
    (repo / ".git").mkdir(parents=True)
    with pytest.raises(srm.RefusedDelete):
        srm.check(repo, force=True)


def test_campaign_capture_refuses_unmarked_out(tmp_path):
    rt = load("campaign_rt", "tools/campaign_save_roundtrip.py")
    deploy = tmp_path / "deploy"
    deploy.mkdir()
    (deploy / "mc2.exe").write_text("")
    out = populated(tmp_path)
    args = SimpleNamespace(deploy=str(deploy), out=str(out), force=False)
    with pytest.raises(SystemExit):
        rt.capture(args)
    assert (out / "precious.txt").exists()


def test_package_overwrite_refuses_unmarked_dir(tmp_path):
    sys.path.insert(0, str(ROOT / "tools"))
    from content_pipeline import package
    out = populated(tmp_path)
    with pytest.raises(srm.RefusedDelete):
        package.build_package([], out, mod_id="m", overwrite=True)
    assert (out / "precious.txt").exists()


def test_macos_bundle_refuses_unmarked_out(tmp_path, monkeypatch):
    macos = load("macos_rel", "scripts/build_release_macos.py")
    monkeypatch.setattr(macos.sys, "platform", "darwin")
    out = populated(tmp_path)
    args = SimpleNamespace(out=out, force=False, lib_dir=[], install=tmp_path)
    with pytest.raises(SystemExit):
        macos.bundle(args)
    assert (out / "precious.txt").exists()


def test_reload_leak_refuses_unmarked_stage(tmp_path, monkeypatch):
    rl = load("reload_leak_t", "tools/reload_leak.py")
    install = tmp_path / "inst"
    install.mkdir()
    (install / rl.EXE_NAME).write_text("a")
    tree = tmp_path / "tree"
    tree.mkdir()
    (tree / rl.EXE_NAME).write_text("b")
    stage = populated(tmp_path)
    (stage / rl.EXE_NAME).write_text("c")
    monkeypatch.setattr(rl.stages, "preflight", lambda *_: None)
    args = SimpleNamespace(build_tree=str(tree), install=str(install), stage=str(stage), no_build=True, restage=False, jobs=1)
    stage_dir, rc = rl.stage_if_needed(args)
    assert stage_dir is None and rc != 0
    assert (stage / "precious.txt").exists()


@pytest.mark.parametrize("header", ["MC2REPLAY ", "MC2REPLAY  \n"])
def test_header_only_replay_is_a_value_error(tmp_path, header):
    replay = load("command_replay_t", "tools/command_replay.py")
    path = tmp_path / "r.txt"
    path.write_text(header + "\nE 0 0\n")
    with pytest.raises(ValueError, match="invalid replay header"):
        replay.inspect(path)
