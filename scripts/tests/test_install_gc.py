"""install_gc TTL policy + lane_slot._gc safety, on fake dirs only (rmtree is stubbed where a real tree would be deleted)."""
import os
import subprocess
import sys
import time
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import console_child  # noqa: E402
import install_gc  # noqa: E402
import lane_slot  # noqa: E402
from smoke_lib import paths  # noqa: E402


@pytest.mark.parametrize("name", ["detached-ab12cd34", "merge-1211-b", "perf036-abbefore", "x.partial-9f", "perf036-tip", "perf036-ctrla", "pc-ab-before"])
def test_transient_names_get_two_hours(name):
    assert install_gc.is_transient(name)
    assert install_gc.ttl_hours(name) == 2.0
    assert install_gc.ttl_hours(name, 1.0) == 1.0


@pytest.mark.parametrize("name", ["hud-ui-10-1", "toy-props-registry", "pc-lane-03", "wt-pool-03"])
def test_other_lane_installs_get_six_hours(name):
    assert not install_gc.is_transient(name)
    assert install_gc.ttl_hours(name) == 6.0


@pytest.mark.parametrize("name", ["merge-gate", "mod_smoke-stage", "owner-test-1", "owner-test-xyz", "_lean-seed", "_pak-cache", "v0.4c", "mc2-win64-v0.4",
                                  "merge-acceptance", "mods-x", "merge-gate.partial-1"])
def test_protected_names_are_never_transient_and_shared(name):
    assert paths.is_protected_install(name)
    assert not install_gc.is_transient(name)
    assert lane_slot.PROTECTED is paths.PROTECTED_PREFIXES


def test_holders_matches_exe_cwd_and_cmdline_with_boundary():
    inst = "D:/mc2-installs/lane-x"
    inv = [(1, ["D:\\mc2-installs\\lane-x\\mc2.exe"]), (2, ["python", "cap.py", "--install", "D:/mc2-installs/lane-x"]),
           (3, ["D:/mc2-installs/lane-xyz/mc2.exe"]), (4, ["C:/other.exe"]), (5, ["x", '"D:/mc2-installs/lane-x/mods"'])]
    assert install_gc.holders(inst, inv) == [1, 2, 5]


@pytest.fixture
def fake_gc(tmp_path, monkeypatch):
    root = tmp_path / "installs"
    root.mkdir()
    monkeypatch.setattr(lane_slot, "INSTALLS", str(root))
    monkeypatch.setattr(lane_slot, "LANE_INSTALLS", str(root))
    monkeypatch.setattr(lane_slot, "SCRATCH", str(tmp_path / "scratch"))
    monkeypatch.setattr(lane_slot, "CRASH_ARCHIVE", str(tmp_path / "crash"))
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", [])
    monkeypatch.setattr(lane_slot, "git", lambda *a, **k: (0, "", ""))
    monkeypatch.setattr(lane_slot, "integration", lambda: "origin/main")
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=100 * 2**30))
    removed = []
    monkeypatch.setattr(lane_slot.shutil, "rmtree", lambda p: removed.append(Path(p).name))

    def make(name, age_h, size=10):
        d = root / name
        d.mkdir()
        (d / "f.bin").write_bytes(b"x" * size)
        t = time.time() - age_h * 3600
        os.utime(d / "f.bin", (t, t))
        os.utime(d, (t, t))
        return d

    return SimpleNamespace(root=root, make=make, removed=removed)


def run_gc(fake, hours=6, dry_run=False, inventory=()):
    return lane_slot._gc([], hours, dry_run, inventory=list(inventory))


def test_ttl_classes_on_fake_dirs(fake_gc):
    for n, age in [("detached-aaaa1111", 3), ("detached-bbbb2222", 1), ("merge-1211-b", 2.5), ("hud-ui", 3), ("hud-old", 7),
                   ("perf-abbefore", 2.2), ("w.partial-zz", 5), ("perf-tip", 1.5)]:
        fake_gc.make(n, age)
    run_gc(fake_gc)
    assert sorted(fake_gc.removed) == ["detached-aaaa1111", "hud-old", "merge-1211-b", "perf-abbefore", "w.partial-zz"]


def test_protected_never_deleted_even_when_ancient_or_low_disk(fake_gc, monkeypatch):
    names = ["merge-gate", "mod_smoke-stage", "owner-test-a", "_lean-seed", "_pak-cache", "v0.4c"]
    for n in names:
        fake_gc.make(n, 999)
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=1))
    run_gc(fake_gc, hours=0)
    assert fake_gc.removed == []
    assert all((fake_gc.root / n).exists() for n in names)


def test_running_process_blocks_delete_and_unreadable_inventory_fails_closed(fake_gc, monkeypatch):
    fake_gc.make("detached-live0000", 50)
    fake_gc.make("detached-idle0000", 50)
    inv = [(7, [str(fake_gc.root / "detached-live0000" / "mc2.exe")])]
    run_gc(fake_gc, inventory=inv)
    assert fake_gc.removed == ["detached-idle0000"]
    fake_gc.removed.clear()

    def boom():
        raise install_gc.InventoryUnavailable("no psutil")
    monkeypatch.setattr(install_gc, "process_inventory", boom)
    lane_slot._gc([], 6, False, inventory=None)
    assert fake_gc.removed == []


def test_dry_run_deletes_nothing_and_reports_gb(fake_gc, capsys):
    fake_gc.make("detached-aaaa1111", 5, size=2048)
    fake_gc.make("hud-new", 1)
    out = run_gc(fake_gc, dry_run=True)
    text = capsys.readouterr().out
    assert fake_gc.removed == [] and len(out) == 1
    assert "WOULD delete" in text and "detached-aaaa1111" in text and "would free 0.00 GB in 1 dirs" in text


def test_a_standing_install_never_ages_and_goes_only_under_the_floor(fake_gc, monkeypatch):
    standing = ["pc-lane-04", "pc-lane-04-b", "wt-pool-24", "wt-pool-24-b"]
    for name in standing:
        fake_gc.make(name, 999)
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=70 * 2**30))
    run_gc(fake_gc)
    assert fake_gc.removed == []
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=5 * 2**30))
    run_gc(fake_gc)
    assert sorted(fake_gc.removed) == standing


def test_live_lane_install_in_queue_running_is_never_deleted(fake_gc, monkeypatch, tmp_path):
    """12-17: gc on 2703f64bd4 would have deleted running lane 182's install (no registry claim, pool worktree)."""
    running = tmp_path / "running"
    running.mkdir()
    (running / "182-mod-mech-name-icon-capture-1217.md").write_text("branch: claude/mod-mech-name-icon-capture-1217\nclass: impl\n", encoding="utf-8")
    (running / "200-perf-x.md").write_text("branch: claude/perf-32-props-registry-1217\n", encoding="utf-8")
    monkeypatch.setattr(lane_slot, "RUNNING_BRIEFS", str(running))
    for n in ("mod-mech-name-icon-capture-1217", "claude-perf-32-props-registry-1217", "hud-old"):
        fake_gc.make(n, 999)
    run_gc(fake_gc)
    assert fake_gc.removed == ["hud-old"]


def test_gc_asks_git_once_which_branches_are_merged(fake_gc, tmp_path, monkeypatch):
    """A merged branch's install goes at any age, an open one's stays; one git call decides all of them (one per branch: 1839 starts, 88 s, 12-22)."""
    repo, calls = tmp_path / "repo", []
    repo.mkdir()

    def git(root, *args, **k):
        calls.append(args)
        r = console_child.run_console(subprocess.run, ["git", "-C", str(repo), "-c", "user.name=t", "-c", "user.email=t@t", *args], capture_output=True, text=True)
        return r.returncode, r.stdout.strip(), r.stderr.strip()
    names = [f"done-{i}" for i in range(4)] + ["open"]
    for args in (["init", "-q", "-b", "main"], ["commit", "-q", "--allow-empty", "-m", "a"], *(["branch", f"claude/{n}"] for n in names[:4]),
                 ["checkout", "-q", "-b", "claude/open"], ["commit", "-q", "--allow-empty", "-m", "lane"]):
        assert git(None, *args)[0] == 0
    monkeypatch.setattr(lane_slot, "git", git)
    monkeypatch.setattr(lane_slot, "integration", lambda: "main")
    monkeypatch.setattr(lane_slot, "install_roots", lambda: (str(fake_gc.root),))
    monkeypatch.setattr(lane_slot, "install_dirs", lambda branch: [f"{fake_gc.root}/{branch.split('/')[-1]}"])
    for n in names:
        fake_gc.make(n, 0.1)
    calls.clear()
    run_gc(fake_gc)
    assert sorted(fake_gc.removed) == names[:4]
    assert len(calls) == 2, calls
