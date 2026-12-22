"""GUARD sim-clone-paks 12-22: a merge window's sim clone takes over the last clone's private paks instead of copying 6.9 GB, unless either side changed."""
import importlib.util
import os
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tools")]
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
