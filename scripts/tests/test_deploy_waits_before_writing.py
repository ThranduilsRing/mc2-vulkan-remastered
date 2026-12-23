"""What a deploy has to build or cook comes before its first write, and a publish after a gated merge builds in the merge's place.

12-22: the publish of merge-1222-052731 wrote its marker and the new mc2.exe into v0.4, then waited 11 min in the build line (importer build) behind
two lane builds, while the slots reserved for merges were free."""
import json
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from scripts import deploy_payload as dp  # noqa: E402
import asset_parity  # noqa: E402  (deploy_payload put scripts/ on the path)
import build_tokens  # noqa: E402
import deploy_coherence_gate as gate  # noqa: E402
import kit_payload as kit  # noqa: E402

TREE = {"overrides": [{"replaces": "tree:palm", "source": "palm.glb", "materials": {"version": 2}}]}


@pytest.fixture(params=["v0.4 publish", "lane install"])
def deploy(request, tmp_path, monkeypatch):
    """deploy(importer) runs run_deploy() on tmp_path/target with `importer` as the model importer's build."""
    build, target, v04 = tmp_path / "build", tmp_path / "target", request.param == "v0.4 publish"
    build.mkdir()
    (build / "mc2").write_bytes(b"new exe")
    for rel, data in {"mc2": b"old exe", dp.REUSE_NAME: b"{}", "data/model_overrides/models.json": json.dumps(TREE).encode(),
                      "data/model_overrides/palm.glb": b"palm"}.items():
        (target / rel).parent.mkdir(parents=True, exist_ok=True)
        (target / rel).write_bytes(data)
    for name in ("seed_build_dlls", "check_exe_fresh", "check_free_space_for_payload", "check_hardlink_isolation", "ensure_engine_normal_cooks",
                 "cook_mod_visual_heights", "write_manifest", "verdict_exe_refusal", "record_deploy_inputs", "refresh_mc2x_compat"):
        monkeypatch.setattr(dp, name, lambda *a, **kw: None)
    monkeypatch.setattr(dp, "is_v04_game_publish", lambda *a: v04)
    monkeypatch.setattr(dp, "git_head", lambda *a: "head")
    monkeypatch.setattr(dp, "deploy_inputs", lambda *a: {})
    monkeypatch.setattr(dp, "require_head_exe", lambda *a: {"dirty": False})
    monkeypatch.setattr(dp, "check_install_complete", lambda *a: [])
    monkeypatch.setattr(dp, "ensure_terrain_materials", lambda *a: {})
    monkeypatch.setattr(dp, "enumerate_payload", lambda *a, **kw: [(str(build / "mc2"), "mc2", "exe")])
    monkeypatch.setattr(asset_parity, "enforce", lambda *a, **kw: None)
    monkeypatch.setenv("MC2_ASSET_PARITY_REF", str(tmp_path / "no-reference"))
    monkeypatch.setenv("MC2_COOK_CACHE", str(tmp_path / "cook-cache"))
    monkeypatch.setenv("MC2_LANE_SCRATCH", str(tmp_path / "scratch"))
    monkeypatch.delenv("MC2_BOX_MERGE", raising=False)
    monkeypatch.setattr(dp.subprocess, "run", lambda *a, **kw: SimpleNamespace(stdout=b"" if "ls-files" in a[0] else "", returncode=0))
    monkeypatch.setattr(kit, "importer_source_key", lambda *a: "key")
    monkeypatch.setattr(kit, "ready_importer", lambda *a: None)
    monkeypatch.setattr(kit, "share_importer", lambda *a: None)
    args = SimpleNamespace(target="game" if v04 else None, allow_new_target=True, allow_stale_exe=False, build64_root=None, classic_assets=False,
                           skip_kit=False, require_clean=False, full_verify=False, allow_stale_pdb=False, preserve=[], no_asset_sync=False,
                           no_pack=True, verdict=None)

    def run(importer):
        monkeypatch.setattr(kit, "build_importer", importer)
        monkeypatch.setattr(dp, "_MARKER_DUE", [(str(target), "this deploy")])
        dp.run_deploy(args, str(tmp_path), str(build), str(target), "mc2", "mc2.pdb")
    run.target, run.v04 = target, v04
    return run


def _files(folder):
    """Without the hash cache: it stays true whether the deploy goes on or not (begin_install_writes())."""
    return {p.relative_to(folder).as_posix(): p.read_bytes() for p in Path(folder).rglob("*") if p.is_file() and p.name != ".deploy-receipts.json"}


def test_the_install_is_whole_while_the_importer_build_waits(deploy, monkeypatch):
    before, seen = _files(deploy.target), []

    def looks(what):
        seen.append((what, _files(deploy.target) == before, gate.in_progress(deploy.target) is None))

    def cook(command, cwd, **kw):   # the importer cooking palm.glb: no recipe of it is in the shared cache yet
        looks("cook")
        (Path(cwd) / "cache/content-model" / f"model-{'a' * 16}.mci").write_bytes(b"recipe")
        return SimpleNamespace(returncode=0, stdout=f"[CONTENT_COOK] key={'a' * 16}", stderr="")
    trees = kit.finish_trees
    monkeypatch.setattr(kit, "finish_trees", lambda target, tool, cooker=None, **kw: trees(target, tool, cook, **kw))
    deploy(lambda root: looks("importer build") or "importer")
    assert seen == [("importer build", True, True), ("cook", True, True)]   # one cook, and not in the install
    assert (deploy.target / "mc2").read_bytes() == b"new exe" and gate.in_progress(deploy.target)   # main() lifts the marker
    assert (deploy.target / "cache/content-model" / f"model-{'a' * 16}.mci").read_bytes() == b"recipe"


def test_a_failed_importer_build_leaves_v04_as_it_was(deploy):
    def broken(root):
        raise ValueError("pinned kit importer build failed")
    before = _files(deploy.target)
    if deploy.v04:
        with pytest.raises(SystemExit):
            deploy(broken)
        assert _files(deploy.target) == before and gate.in_progress(deploy.target) is None
    else:   # a lane install goes on: its game cooks the models itself
        deploy(broken)
        assert (deploy.target / "mc2").read_bytes() == b"new exe"


def test_a_publish_builds_in_the_merges_place(deploy, tmp_path, monkeypatch):
    pool, line = tmp_path / "BUILD_POOL", str(tmp_path / "tokens")
    pool.write_text("12 2 6\n")
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(pool))
    monkeypatch.setattr(kit, "finish_trees", lambda *a, **kw: None)
    got = []

    def importer(root):
        with build_tokens.acquire(4, total=12, directory=line, timeout_s=0) as mine:
            got.append(len(mine))
        return "importer"
    with build_tokens.acquire(6, total=12, directory=line, timeout_s=0) as lanes:
        assert len(lanes) == 6   # the whole lane share; the other six are the merge reserve
        deploy(importer)
    assert got == [4 if deploy.v04 else 0]   # a lane install stays in the lanes' line
    assert "MC2_BOX_MERGE" not in dp.os.environ
