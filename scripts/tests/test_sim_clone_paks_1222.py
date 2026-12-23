"""GUARD sim-clone-paks 12-22: a merge window's sim clone takes over the last clone's private paks instead of copying 6.9 GB, unless either side changed."""
import importlib.util
import os
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tools")]
import deploy_payload as dp  # noqa: E402
import pc_run  # noqa: E402

spec = importlib.util.spec_from_file_location("make_isolated_deploy_1222", ROOT / "scripts" / "make-isolated-deploy.py")
mid = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mid)
PAKS = ("paks/loose.mc2pak", "paks/stock.mc2pak")


@pytest.fixture()
def window(tmp_path, monkeypatch):
    """window() = one merge window: a clone is built, used and released -> the files it copied."""
    src, dest = tmp_path / "standing", tmp_path / "standing-sim"
    for rel in (*PAKS, "mc2.exe"):
        (src / rel).parent.mkdir(parents=True, exist_ok=True)
        (src / rel).write_bytes(rel.encode() * 50)
    monkeypatch.setenv("MC2_BOX_MERGE", "1")

    def run(use=lambda dest: None):
        copied, copy2 = [], mid.shutil.copy2
        with monkeypatch.context() as m:
            m.setattr(mid.shutil, "copy2", lambda a, b: copied.append(Path(a).relative_to(src).as_posix()) or copy2(a, b))
            pc_run._SIM_OWNERS[str(dest)] = pc_run.sim_clone_owner(dest)
            pc_run.delete_sim_clone(dest)   # as clone_install_for does before it builds
            kept = mid.KeptPaks(pc_run.kept_paks(dest), src)
            mid.build(src, dest, [], [(rel, 1) for rel in (*PAKS, "mc2.exe")], None, kept)
            kept.save()
        assert all((dest / rel).read_bytes() == (src / rel).read_bytes() for rel in (*PAKS, "mc2.exe"))
        assert all(os.stat(dest / rel).st_ino != os.stat(src / rel).st_ino for rel in PAKS)   # private, never a shared inode
        use(dest)
        pc_run.release_sim_clone(dest)
        assert not dest.exists()
        return sorted(copied)
    run.src, run.dest = src, dest
    return run


def test_the_next_window_copies_no_pak(window):
    assert window() == sorted([*PAKS, "mc2.exe"])
    assert window() == window() == ["mc2.exe"]


def _same_size_and_time(path):
    st = path.stat()
    path.write_bytes(b"X" * st.st_size)
    os.utime(path, ns=(st.st_atime_ns, st.st_mtime_ns))


def _swap(path):
    st, new = path.stat(), path.with_suffix(".new")
    new.write_bytes(b"Y" * st.st_size)
    os.utime(new, ns=(st.st_atime_ns, st.st_mtime_ns))
    os.replace(new, path)


@pytest.mark.parametrize("change", [_same_size_and_time, _swap])
@pytest.mark.parametrize("side", ["source", "clone", "kept"])
def test_a_pak_that_changed_on_either_side_is_copied_again(window, change, side):
    window()
    if side == "clone":
        window(lambda dest: change(dest / PAKS[0]))   # a sim row wrote into its clone's pak
    else:
        change(window.src / PAKS[0] if side == "source" else pc_run.kept_paks(window.dest) / PAKS[0])
    assert window() == sorted([PAKS[0], "mc2.exe"])


def test_paks_of_another_install_a_lost_record_or_a_killed_window_never_go_in_unseen(window, tmp_path):
    window()
    kept = pc_run.kept_paks(window.dest)
    assert mid.KeptPaks(kept, tmp_path / "other").rows == {}
    (kept / "kept.json").write_text("{", encoding="utf-8")
    assert window() == sorted([*PAKS, "mc2.exe"])
    (window.dest / "paks").mkdir(parents=True)                                       # a killed window left half a clone and no record of it
    (window.dest / PAKS[0]).write_bytes(b"half")
    assert window() == sorted([*PAKS, "mc2.exe"])


def test_a_lanes_clone_keeps_nothing(window, monkeypatch):
    monkeypatch.delenv("MC2_BOX_MERGE")
    monkeypatch.delenv("MC2_IN_GATE", raising=False)
    window()
    assert not (pc_run.kept_paks(window.dest) / "paks").exists()


def test_the_clone_command_names_the_kept_folder_in_a_merge_only(tmp_path, monkeypatch):
    ran = []
    monkeypatch.setattr(pc_run, "run_cmd", lambda cmd, *a, **k: ran.append([str(x) for x in cmd]) or 1)
    ctx = pc_run.Ctx(tmp_path / "repo", tmp_path / "inst", tmp_path / "out", 4)
    for merge in ("1", "0"):
        monkeypatch.setenv("MC2_BOX_MERGE", merge)
        monkeypatch.setenv("MC2_IN_GATE", "0")
        pc_run.clone_install_for([], ctx, None)
    assert ran[0][-2:] == ["--kept-paks", str(tmp_path / "inst-sim.kept")] and "--kept-paks" not in ran[1]


SHARED = ("data/model_overrides/tree/lod0.glb", "data/tree_maker/a.ktx2", "data/art/b.ktx2", "data/tgl/stock.tgl")
OWN = ("mc2.exe", "system.cfg", "paks/loose.mc2pak", "data/textures/5.0.r256.m1.0123456789abcdef.txm", "data/textures/a.ktx2", "data/tgl/128/a.tga.cookstamp",
       "data/art/look.ini")
OLD_TILE = "data/textures/5.0.txm"


@pytest.fixture()
def clone(tmp_path, monkeypatch):
    """(source, clone) as pc_run makes them for the simulation rows."""
    monkeypatch.setenv("MC2_ISO_ALLOW_SYSTEM_DRIVE", "1")
    src, dest = tmp_path / "standing", tmp_path / "standing-sim"
    for rel in (*SHARED, *OWN, OLD_TILE):
        (src / rel).parent.mkdir(parents=True, exist_ok=True)
        (src / rel).write_bytes(rel.encode())
    assert mid.main(["--from", str(src), "--to", str(dest), "--snapshot", "--share-payload"]) == 0
    return src, dest


def test_the_clone_links_what_only_a_deploy_writes(clone):
    """12-23: 2 GB of models and tree pictures were copied into the clone of each merge."""
    src, dest = clone
    assert all((dest / rel).samefile(src / rel) for rel in SHARED)
    assert all((dest / rel).read_bytes() == (src / rel).read_bytes() and not (dest / rel).samefile(src / rel) for rel in OWN)
    assert not (dest / OLD_TILE).exists() and (src / OLD_TILE).is_file()
    for rel in OWN:      # what a game writes in place
        (dest / rel).write_bytes(b"written by a row")
        assert (src / rel).read_bytes() == rel.encode()


def test_a_deploy_beside_a_clone_that_was_left_over_goes_on_and_changes_only_its_own(clone, tmp_path, monkeypatch):
    src, dest = clone
    monkeypatch.setenv("MC2_COOK_CACHE", str(tmp_path / "cook-cache"))
    for name in ("ensure_terrain_materials", "ensure_engine_normal_cooks", "retire_unowned"):
        monkeypatch.setattr(dp, name, lambda *a, **k: {})
    monkeypatch.setattr(dp, "seed_receipt_rows", lambda target: {})
    items = []
    for rel, data in ((SHARED[0], b"a new model"), (SHARED[1], SHARED[1].encode())):
        (tmp_path / "build" / rel).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / "build" / rel).write_bytes(data)
        items.append((str(tmp_path / "build" / rel), rel, "support"))
    verified = dp.prepare_seed_delta(items, str(src), allow_legacy=True)
    dp.check_hardlink_isolation([i for i in items if i[1] not in verified], str(src))
    dp.deploy(items, str(src), False, verified=verified)
    assert (src / SHARED[0]).read_bytes() == b"a new model" and (dest / SHARED[0]).read_bytes() == SHARED[0].encode()
    assert (src / SHARED[1]).read_bytes() == (dest / SHARED[1]).read_bytes() == SHARED[1].encode()


def test_payload_is_shared_only_in_a_snapshot(tmp_path, monkeypatch, capsys):
    monkeypatch.setenv("MC2_ISO_ALLOW_SYSTEM_DRIVE", "1")
    (tmp_path / "a").mkdir()
    with pytest.raises(SystemExit):
        mid.main(["--from", str(tmp_path / "a"), "--to", str(tmp_path / "b"), "--share-payload"])
    assert "goes with --snapshot" in capsys.readouterr().err and not (tmp_path / "b").exists()
