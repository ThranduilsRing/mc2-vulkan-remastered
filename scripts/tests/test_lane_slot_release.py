"""lane_slot release: drops the slot's registry claim, refuses a dirty slot (--discard archives the diff), status shows the claimer."""
import os
import subprocess
import sys
import time
import tarfile
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tools", "repo_intel"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import lane_slot  # noqa: E402
import lane_registry  # noqa: E402
import console_child  # noqa: E402


def _git(r, *a):
    console_child.run_console(subprocess.run, ["git", "-C", r, *a], check=True, capture_output=True)


@pytest.fixture
def slot(tmp_path, monkeypatch):
    """A temp git repo acting as both main root and slot01, on a lane branch, with a temp registry."""
    r = str(tmp_path / "repo").replace("\\", "/")
    _git(str(tmp_path), "init", "-q", r)
    for k, v in (("user.email", "t@t"), ("user.name", "t")):
        _git(r, "config", k, v)
    Path(r, "a.txt").write_text("one\n")
    _git(r, "add", "a.txt")
    _git(r, "commit", "-qm", "init")
    _git(r, "branch", "-M", lane_slot.NIFTY)
    _git(r, "branch", lane_slot.PLAY)
    _git(r, "switch", "-qc", "claude/lane-x")
    monkeypatch.setenv("MC2_LANE_REGISTRY_PATH", str(tmp_path / "reg.json"))
    monkeypatch.setattr(lane_slot, "MAIN_ROOT", r)
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", [r])
    monkeypatch.setattr(lane_slot, "SCRATCH", str(tmp_path / "scratch"))
    monkeypatch.setattr(lane_slot, "INSTALLS", str(tmp_path / "inst"))
    monkeypatch.setattr(lane_slot, "LANE_INSTALLS", str(tmp_path / "inst"))
    monkeypatch.setattr(lane_slot, "STRAY_DIR", str(tmp_path / "stray"))
    monkeypatch.setattr(lane_slot, "MIN_FREE_GB", (0, 0, 0))   # the host's real free space is not under test unless a test sets it
    return r


def _names():
    return {e["name"] for e in lane_registry.list_lanes(Path(lane_slot.MAIN_ROOT))["lanes"]}


@pytest.mark.parametrize("block", ["dirty", "claimed", "unmerged", "attached", "registry", "warm", "ninja", "log", None])
def test_retire_checks_before_removing(slot, tmp_path, monkeypatch, block):
    retired = str(tmp_path / "mc2-slot08").replace("\\", "/")
    _git(slot, "worktree", "add", "--detach", retired, lane_slot.PLAY)
    monkeypatch.setattr(lane_slot, "known_slots", lambda: [slot, retired])
    from contextlib import ExitStack
    resources = ExitStack()
    if block in ("warm", "ninja", "log"):
        tree = Path(retired, "build64-ninja")
        tree.mkdir()
        _git(retired, "config", "core.excludesFile", str(tmp_path / "ignores"))
        (tmp_path / "ignores").write_text("build*/\n")
        if block == "warm":
            (tree / "warm.pid").write_text(str(os.getpid()))
        elif block == "ninja":
            import build_tokens
            resources.enter_context(build_tokens._lock_file(tree / ".build.lock"))
        else:
            if os.name != "nt":
                pytest.skip("Windows open-log sharing check")
            resources.enter_context((tree / "warm.log").open("w"))
    if block == "dirty":
        Path(retired, "untracked").write_text("keep")
    elif block == "claimed":
        lane_registry.register_lane(Path(slot), "held", worktree=retired)
    elif block == "unmerged":
        _git(retired, "commit", "--allow-empty", "-qm", "unmerged")
    elif block == "attached":
        _git(retired, "switch", "-c", "still-attached")
    elif block == "registry":
        def unreadable(*a):
            raise OSError("registry unavailable")
        monkeypatch.setattr(lane_registry, "list_lanes", unreadable)
    if block:
        message = {"unmerged": "not contained", "attached": "detached", "registry": "cannot check claims"}.get(block, block)
        with resources, pytest.raises(SystemExit, match="live" if block in ("warm", "ninja", "log") else message):
            lane_slot.main(["retire", retired])
        assert Path(retired).is_dir()
        assert retired in lane_slot.git(slot, "worktree", "list", "--porcelain")[1]
    else:
        assert lane_slot.main(["retire", retired]) == 0
        assert not Path(retired).exists()
        assert retired not in lane_slot.git(slot, "worktree", "list", "--porcelain")[1]


def test_retire_refuses_active_pool():
    with pytest.raises(SystemExit, match="not a retiring slot"):
        lane_slot.retire("slot05")


def test_release_retiring_slot_never_starts_warm(slot, monkeypatch):
    monkeypatch.setattr(lane_slot, "known_slots", lambda: [slot])
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", [])
    monkeypatch.setattr(lane_slot, "_start_warm", lambda p: pytest.fail("retiring slot warmed"))
    lane_slot.release(slot, warm=True)


def test_release_prunes_slot_scratch_and_non_warm_trees_only(slot):
    ignores = Path(slot, ".git", "info", "exclude")
    ignores.write_text("scratch/\nbuild*/\n")
    for name in ("scratch", "build-finish-base", "build-clang-rel", "build64-tests", "build-alltargets", "build64-ninja", "build-cc-tests"):
        Path(slot, name).mkdir()
        (Path(slot, name) / "f.bin").write_bytes(b"x")
    Path(slot, "scratch", "old").mkdir()
    _age(Path(slot, "scratch", "old", "f.bin"))
    Path(slot, "scratch", "f.bin").unlink()
    assert sorted(lane_slot.prune_slot_tree(slot)) == sorted(lane_slot.RELEASE_PRUNE)   # release calls this for every mc2-slotNN
    assert [n for n in lane_slot.RELEASE_PRUNE if Path(slot, n).exists()] == []
    assert Path(slot, "build64-ninja", "f.bin").exists() and Path(slot, "build-cc-tests", "f.bin").exists()


def _age(p, secs=3600):
    p.write_bytes(b"x")
    t = time.time() - secs
    os.utime(p, (t, t))
    os.utime(p.parent, (t, t))


def test_prune_never_deletes_a_tree_with_tracked_files(slot):
    Path(slot, "scratch").mkdir()
    Path(slot, "scratch", "kept.txt").write_text("tracked")
    _git(slot, "add", "-f", "scratch/kept.txt")
    _git(slot, "commit", "-qm", "track")
    assert lane_slot.prune_slot_tree(slot) == []
    assert Path(slot, "scratch", "kept.txt").exists()


@pytest.mark.parametrize("failure", ["rc", "timeout"])
def test_prune_keeps_every_tree_when_git_fails(slot, monkeypatch, failure):
    """ls-files failing (index.lock, timeout) must read as 'unknown', never as 'nothing tracked'."""
    for name in lane_slot.RELEASE_PRUNE:
        Path(slot, name).mkdir()
        _age(Path(slot, name, "f.bin"))
    monkeypatch.setattr(lane_slot, "git", lambda *a, **k: (128 if failure == "rc" else lane_slot.TIMED_OUT, "", "index.lock"))
    assert lane_slot.prune_slot_tree(slot) == []
    assert all(Path(slot, n, "f.bin").exists() for n in lane_slot.RELEASE_PRUNE)


def test_prune_skips_recent_folders_and_archives_crash_files(slot, monkeypatch, tmp_path):
    monkeypatch.setattr(lane_slot, "CRASH_ARCHIVE", str(tmp_path / "crashes"))
    s = Path(slot, "scratch")
    (s / "live").mkdir(parents=True)
    (s / "live" / "now.txt").write_text("being written")                 # newer than RECENT_SECS: an agent may still run
    (s / "dead" / "sub").mkdir(parents=True)
    _age(s / "dead" / "sub" / "a.log")
    _age(s / "dead" / "sub" / "crash.dmp")
    _age(s / "dead" / "mc2.pdb")
    lane_slot.prune_slot_tree(slot)
    assert (s / "live" / "now.txt").exists() and not (s / "dead").exists()
    kept = sorted(p.name for p in (tmp_path / "crashes").rglob("*") if p.is_file())
    assert kept == ["crash.dmp", "mc2.pdb"]


def test_prune_continues_past_a_failing_folder_and_a_junction(slot, monkeypatch, tmp_path, capsys):
    s = Path(slot, "scratch")
    for n in ("a", "b"):
        (s / n).mkdir(parents=True)
        _age(s / n / "f.bin")
    outside = tmp_path / "outside"
    outside.mkdir()
    (outside / "keep.txt").write_text("not ours")
    try:
        os.symlink(outside, s / "link", target_is_directory=True)
    except (OSError, NotImplementedError):
        pytest.skip("cannot create a link here")
    real = lane_slot.shutil.rmtree

    def boom(path, **kw):
        if str(path).endswith("a"):
            raise PermissionError("locked")
        return real(path, **kw)
    monkeypatch.setattr(lane_slot.shutil, "rmtree", boom)
    assert lane_slot.prune_slot_tree(slot) == []   # scratch not fully gone
    assert (s / "a").exists() and not (s / "b").exists() and (outside / "keep.txt").exists()
    assert "kept" in capsys.readouterr().out


def test_acquire_refuses_a_new_lane_under_the_disk_floor(slot, monkeypatch, capsys):
    monkeypatch.setattr(lane_slot, "MIN_FREE_GB", (50, 40, 40))
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=10 * 2**30))
    with pytest.raises(SystemExit, match="under the 50 GiB floor"):
        lane_slot.acquire("claude/lane-x", no_warm=True)
    monkeypatch.setenv("MC2_MIN_FREE_GB", "5,5,5")
    lane_slot.check_disk_budget()   # the override lowers every floor below the 10 GiB free, and says so
    assert "override in effect" in capsys.readouterr().out


def test_acquire_checks_the_c_floor(slot, monkeypatch):
    monkeypatch.setattr(lane_slot, "MIN_FREE_GB", (0, 0, 40))
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=10 * 2**30))
    with pytest.raises(SystemExit, match=r"C: \(system\)"):
        lane_slot.check_disk_budget()


def test_release_and_reacquire_keep_install_and_scratch(slot):
    install = Path(lane_slot.INSTALLS) / "lane-x"
    scratch = Path(lane_slot.SCRATCH) / (Path(slot).name + "-proof")
    for p in (install, scratch):
        p.mkdir(parents=True)
        (p / "retained").write_text("cached")
    lane_registry.register_lane(Path(slot), "claude/lane-x", worktree=slot)
    assert lane_slot.release(slot) == []
    lane_slot.acquire("claude/lane-x", no_warm=True)
    assert all((p / "retained").read_text() == "cached" for p in (install, scratch))


def test_release_leaves_the_free_slot_warm_at_the_detached_tip(slot, monkeypatch):
    warmed = []
    _git(slot, "switch", lane_slot.PLAY)
    Path(slot, "a.txt").write_text("play tip\n")
    _git(slot, "commit", "-qam", "play advances")
    play = lane_slot.git(slot, "rev-parse", "HEAD")[1]
    _git(slot, "switch", "claude/lane-x")
    monkeypatch.setattr(lane_slot, "_start_warm", lambda p: warmed.append(console_child.run_console(subprocess.run,
        ["git", "-C", p, "symbolic-ref", "-q", "HEAD"], capture_output=True).returncode))
    monkeypatch.setattr(lane_slot, "host_busy", lambda: False)
    lane_slot.main(["release", slot])
    assert warmed == [1]                                   # started once, on the detached (released) HEAD
    assert lane_slot.git(slot, "rev-parse", "HEAD")[1] == play
    lane_slot.acquire("claude/lane-x", no_warm=True)
    lane_slot.main(["release", slot, "--no-warm"])
    assert warmed == [1]


def test_acquire_prints_no_e_drive_scratch(slot, monkeypatch, capsys):
    import scratch_reap
    monkeypatch.setattr(scratch_reap, "ensure_slot_scratch", lambda s: ["D:/mc2-tmp/" + s, "E:/mc2-tmp/" + s])
    monkeypatch.setattr(lane_slot, "slot_install", lambda p: "D:/mc2-installs/x")
    slot01 = slot[: -len(Path(slot).name)] + "mc2-slot01"
    lane_slot._warm_slot(slot01, True)
    out = capsys.readouterr().out
    assert "D:/mc2-tmp/mc2-slot01" in out and "E:/" not in out


def test_two_branches_acquire_the_same_slot_install(slot, capsys):
    expected = lane_slot.slot_install(slot)
    assert expected == f"{lane_slot.INSTALLS}/pc-lane-01"
    lane_slot.release(slot)
    for branch in ("claude/first", "claude/second"):
        lane_slot.acquire(branch, no_warm=True)
        entries = lane_registry.list_lanes(Path(slot))["lanes"]
        assert next(e for e in entries if e["name"] == branch)["deploy_lane"] == expected
        assert f"install {expected}" in capsys.readouterr().out
        Path(expected).mkdir(parents=True, exist_ok=True)
        Path(expected, "retained").write_text("cache")
        lane_slot.release(slot)
        assert Path(expected, "retained").read_text() == "cache"


@pytest.fixture
def gc_setup(slot, tmp_path, monkeypatch):
    lane_registry.register_lane(Path(slot), "unrelated", worktree="other-slot")
    monkeypatch.setattr(lane_slot, "CRASH_ARCHIVE", str(tmp_path / "archive"))
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=100 * 2**30))
    Path(lane_slot.INSTALLS).mkdir()
    return Path(lane_slot.INSTALLS)


def test_gc_archives_before_delete_and_never_touches_protected(slot, gc_setup, monkeypatch):
    install = gc_setup / "lane-x"
    (install / "crashes").mkdir(parents=True)
    (install / "crashes/failure.dmp").write_bytes(b"dump")
    (install / "mc2.pdb").write_bytes(b"symbols")
    (install / "outside.dmp").write_bytes(b"wer")
    protected = gc_setup / "claude/owner-test-do-not-touch"
    protected.mkdir(parents=True)
    _git(slot, "branch", "claude/owner-test-do-not-touch")
    rmtree = lane_slot.shutil.rmtree

    def checked_delete(path):
        archive = Path(lane_slot.CRASH_ARCHIVE) / "claude/lane-x/crashes"
        assert len(list(archive.rglob("*.dmp"))) == 2
        assert len(list(archive.rglob("*.pdb"))) == 1
        rmtree(path)

    monkeypatch.setattr(lane_slot.shutil, "rmtree", checked_delete)
    assert str(install).replace("\\", "/") in [p.replace("\\", "/") for p in lane_slot.gc()]
    assert not install.exists() and protected.exists()


@pytest.mark.parametrize("policy", ["young", "old", "low", "claimed"])
def test_gc_only_unclaimed_eligible_trees(slot, gc_setup, monkeypatch, policy):
    Path(slot, "a.txt").write_text("unmerged")
    _git(slot, "commit", "-qam", "unmerged")
    install = gc_setup / "lane-x"
    install.mkdir()
    scratch = Path(lane_slot.SCRATCH) / (Path(slot).name + "-proof")
    scratch.mkdir(parents=True)
    if policy == "old":
        for p in (install, scratch):
            os.utime(p, (time.time() - 100 * 3600,) * 2)
    if policy in ("low", "claimed"):
        monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=1))
    if policy == "claimed":
        lane_registry.register_lane(Path(slot), "different-name", worktree=slot)
    lane_slot.gc(hours=72)
    assert install.exists() == (policy in ("young", "claimed"))
    assert scratch.exists() == install.exists()


def test_gc_archive_failure_preserves_install(slot, gc_setup, monkeypatch):
    install = gc_setup / "lane-x"
    install.mkdir()
    (install / "fault.dmp").write_bytes(b"evidence")
    monkeypatch.setattr(lane_slot.shutil, "move", lambda *a: (_ for _ in ()).throw(OSError("archive failed")))
    with pytest.raises(OSError, match="archive failed"):
        lane_slot.gc()
    assert (install / "fault.dmp").exists()


def test_gc_corrupt_registry_fails_closed(slot, gc_setup):
    install = gc_setup / "lane-x"
    install.mkdir()
    lane_registry.store_path(Path(slot)).write_text("broken")
    with pytest.raises(SystemExit, match="nothing deleted"):
        lane_slot.gc()
    assert install.exists()


def test_gc_protects_claimed_slot_aliases_even_under_disk_pressure(slot, gc_setup, monkeypatch):
    lane_registry.register_lane(Path(slot), "other-lane", worktree="A:/Games/mc2-slot09", deploy_lane="custom-install")
    paths = [gc_setup / name for name in ("lane9", "lane09", "slot09", "custom-install")]
    for p in paths:
        p.mkdir()
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=1))
    lane_slot.gc()
    assert all(p.exists() for p in paths)


def test_gc_retains_slot_installs_until_disk_pressure(slot, gc_setup, monkeypatch):
    install = Path(lane_slot.slot_install(slot))
    install.mkdir()
    os.utime(install, (time.time() - 100 * 3600,) * 2)
    lane_slot.gc(hours=0)
    assert install.exists()
    lane_registry.register_lane(Path(slot), "active", worktree=slot)
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=1))
    lane_slot.gc(hours=0)
    assert install.exists()
    lane_registry.release_lane(Path(slot), "active")
    lane_slot.gc(hours=0)
    assert not install.exists()


def test_gc_ages_out_orphaned_branch_install(slot, gc_setup):
    orphan = gc_setup / "deleted-branch"
    orphan.mkdir()
    os.utime(orphan, (time.time() - 100 * 3600,) * 2)
    lane_slot.gc(hours=72)
    assert not orphan.exists()


def test_release_drops_claim_even_when_lane_name_differs_from_branch(slot):
    lane_registry.register_lane(Path(slot), "some-lane", worktree=slot)
    lane_registry.register_lane(Path(slot), "other-lane", worktree="A:/Games/mc2-slot09")
    assert lane_slot.claimed_worktrees() == {lane_slot.norm(slot), lane_slot.norm("A:/Games/mc2-slot09")}
    lane_slot.release(slot)
    assert _names() == {"other-lane"}
    assert lane_slot.git(slot, "symbolic-ref", "-q", "HEAD")[0] != 0  # detached


def test_dirty_slot_refused_then_discard_archives_diff(slot, tmp_path):
    lane_registry.register_lane(Path(slot), "claude/lane-x", worktree=slot)
    Path(slot, "a.txt").write_text("one\nstaged\n")
    _git(slot, "add", "a.txt")
    Path(slot, "a.txt").write_text("one\nstaged\nunstaged\n")
    Path(slot, "new.txt").write_bytes(b"untracked\n")
    with pytest.raises(SystemExit, match="--discard"):
        lane_slot.release(slot)
    assert "claude/lane-x" in _names()  # a refused release changes nothing
    lane_slot.release(slot, discard=True)
    archive, = (tmp_path / "stray").iterdir()
    assert "+staged" in (archive / "index.patch").read_text()
    assert "unstaged" not in (archive / "index.patch").read_text()
    assert "+unstaged" in (archive / "worktree.patch").read_text()
    with tarfile.open(archive / "untracked.tar") as tar:
        assert tar.extractfile("new.txt").read() == b"untracked\n"
    assert lane_slot.git(slot, "status", "--porcelain")[1] == ""
    assert not Path(slot, "new.txt").exists()
    assert _names() == set()


def test_release_keeps_foreign_claim_named_like_branch(slot):
    lane_registry.register_lane(Path(slot), "claude/lane-x", worktree="A:/Games/mc2-slot09")
    lane_registry.register_lane(Path(slot), "local", worktree=slot)
    lane_slot.release(slot)
    assert _names() == {"claude/lane-x"}


def test_index_lock_failure_never_cleans_untracked_or_drops_claim(slot, tmp_path):
    lane_registry.register_lane(Path(slot), "local", worktree=slot)
    Path(slot, "a.txt").write_text("modified\n")
    Path(slot, "new.bin").write_bytes(b"\x00keep\xff")
    Path(slot, ".git/index.lock").write_text("injected lock")
    with pytest.raises(SystemExit, match="reset failed"):
        lane_slot.release(slot, discard=True)
    assert Path(slot, "new.bin").read_bytes() == b"\x00keep\xff"
    assert Path(slot, "a.txt").read_text() == "modified\n"
    assert _names() == {"local"}
    archive, = (tmp_path / "stray").iterdir()
    with tarfile.open(archive / "untracked.tar") as tar:
        assert tar.extractfile("new.bin").read() == b"\x00keep\xff"


@pytest.mark.parametrize("failure", ["index", "worktree", "list", "tar", "clean"])
def test_archive_and_cleanup_failures_abort_release(slot, monkeypatch, failure):
    lane_registry.register_lane(Path(slot), "local", worktree=slot)
    Path(slot, "new.txt").write_text("keep")
    real_git = lane_slot.git
    calls = []

    def git(path, *args):
        calls.append(args)
        if ((failure == "index" and "--cached" in args)
                or (failure == "worktree" and args[0] == "diff" and "--cached" not in args)
                or (failure == "clean" and args[0] == "clean")):
            return 1, "", "injected failure"
        return real_git(path, *args)

    monkeypatch.setattr(lane_slot, "git", git)
    if failure == "list":
        real_run = lane_slot.subprocess.run

        def run(cmd, **kwargs):
            if "ls-files" in cmd:
                raise subprocess.CalledProcessError(1, cmd)
            return real_run(cmd, **kwargs)

        monkeypatch.setattr(lane_slot.subprocess, "run", run)
    if failure == "tar":
        monkeypatch.setattr(tarfile.TarFile, "add", lambda *a, **k: (_ for _ in ()).throw(OSError("injected archive failure")))
    with pytest.raises(SystemExit, match="failed"):
        lane_slot.release(slot, discard=True)
    assert Path(slot, "new.txt").read_text() == "keep"
    assert _names() == {"local"}
    if failure != "clean":
        assert not any(c[0] in ("reset", "clean") for c in calls)


def test_registry_failure_is_reported(slot, monkeypatch):
    monkeypatch.setattr(lane_registry, "release_worktree", lambda *a: (_ for _ in ()).throw(OSError("registry unavailable")))
    with pytest.raises(SystemExit, match="registry release failed"):
        lane_slot.drop_claims(slot)


def test_status_shows_claimer_and_age(slot, capsys):
    lane_registry.register_lane(Path(slot), "some-lane", worktree=slot)
    lane_slot.status()
    out = capsys.readouterr().out
    assert "some-lane (" in out and "claim" in out
    assert lane_slot.fmt_age(5 * 3600 + 120) == "5h02m" and lane_slot.fmt_age(90) == "1m"


def _exclude_text(r):
    rc, p, _ = lane_slot.git(r, "rev-parse", "--git-path", "info/exclude")
    f = Path(p) if os.path.isabs(p) else Path(r, p)
    return f.read_text() if f.exists() else ""


def test_hook_seeded_agent_file_alone_is_clean(slot):
    Path(slot, ".claude", "agents").mkdir(parents=True)
    Path(slot, ".claude", "agents", "mc2-lane.md").write_text("seeded")
    assert lane_slot.slot_info(slot, set())["clean"]


def test_notes_only_worktree_is_not_free(slot):
    Path(slot, "notes").mkdir()
    Path(slot, "notes", "lane-state.md").write_text("n")
    info = lane_slot.slot_info(slot, set())
    assert not info["clean"] and not lane_slot.is_free(info)


def test_discard_archives_notes_and_acquire_writes_no_common_exclude(slot, tmp_path):
    lane_slot.acquire("claude/lane-y", no_warm=True)
    assert "notes/" not in _exclude_text(slot).splitlines()
    Path(slot, "notes").mkdir()
    Path(slot, "notes", "lane-state.md").write_text("keep me")
    lane_slot.release(slot, discard=True)
    archives = list(Path(lane_slot.STRAY_DIR).rglob("untracked.tar"))
    assert archives
    with tarfile.open(archives[0]) as tar:
        assert "notes/lane-state.md" in tar.getnames()


def test_stale_excludes_are_stripped_on_acquire_idempotently(slot):
    rc, p, _ = lane_slot.git(slot, "rev-parse", "--git-path", "info/exclude")
    exclude = Path(p) if os.path.isabs(p) else Path(slot, p)
    exclude.parent.mkdir(parents=True, exist_ok=True)
    exclude.write_text("/sniff.dat\n.claude/agents/mc2-lane.md\nnotes/\n/keep/\n")
    lane_slot.acquire("claude/lane-y", no_warm=True)
    assert exclude.read_text() == "/sniff.dat\n/keep/\n"
    assert lane_slot.strip_stale_excludes() is False
    Path(slot, "notes").mkdir()
    Path(slot, "notes", "x.md").write_text("n")
    assert "notes/" in lane_slot.git(slot, "status", "--porcelain")[1]


def test_acquire_refuses_when_registration_fails(slot, monkeypatch):
    monkeypatch.setattr(lane_registry, "register_lane", lambda *a, **k: (_ for _ in ()).throw(OSError("registry unavailable")))
    with pytest.raises(SystemExit, match="registration failed"):
        lane_slot.acquire("claude/lane-z", no_warm=True)


def test_gc_tolerates_evidence_disappearing_during_move(slot, gc_setup, monkeypatch):
    install = gc_setup / "lane-x"
    install.mkdir()
    (install / "fault.dmp").write_bytes(b"evidence")

    def vanished(src, dst):
        Path(src).unlink()
        raise FileNotFoundError(src)

    monkeypatch.setattr(lane_slot.shutil, "move", vanished)
    lane_slot.gc()
    assert not install.exists()


def test_gc_missing_archive_destination_preserves_evidence(slot, gc_setup, monkeypatch):
    install = gc_setup / "lane-x"
    install.mkdir()
    evidence = install / "fault.dmp"
    evidence.write_bytes(b"evidence")
    monkeypatch.setattr(lane_slot.shutil, "move", lambda *a: (_ for _ in ()).throw(FileNotFoundError("destination")))
    with pytest.raises(FileNotFoundError, match="destination"):
        lane_slot.gc()
    assert evidence.read_bytes() == b"evidence"


def test_gc_slow_delete_does_not_hold_registry_lock(slot, gc_setup, monkeypatch):
    """gc-lock-1212: a long rmtree must run OUTSIDE the registry lock (status/release/acquire used to hang for the whole delete)."""
    import threading
    install = gc_setup / "lane-x"
    install.mkdir()
    (install / "f.bin").write_bytes(b"x")
    os.utime(install, (time.time() - 100 * 3600,) * 2)
    rmtree = lane_slot.shutil.rmtree
    started, release = threading.Event(), threading.Event()

    def slow(path, *a, **k):
        started.set()
        assert release.wait(30)
        rmtree(path, *a, **k)

    monkeypatch.setattr(lane_slot.shutil, "rmtree", slow)
    out = []
    t = threading.Thread(target=lambda: out.append(lane_slot.gc()))
    t.start()
    try:
        assert started.wait(30)
        t0 = time.time()
        lane_registry.register_lane(Path(slot), "late-claim", worktree="other-slot2")   # needs the registry lock
        with lane_registry._lock(lane_registry.store_path(Path(slot))):
            pass
        assert time.time() - t0 < 3
    finally:
        release.set()
        t.join(30)
    assert not install.exists() and not list(gc_setup.glob("*gc-deleting*"))


def test_gc_claim_after_plan_keeps_install(slot, gc_setup, monkeypatch):
    """A claim that lands between the plan and the reservation wins: the install is kept, never renamed or deleted."""
    install = gc_setup / "lane-late"
    install.mkdir()
    os.utime(install, (time.time() - 100 * 3600,) * 2)
    real = lane_slot.install_gc.holders

    def claim_during_plan(path, inv):   # runs after the plan decided to delete, before the reservation
        lane_registry.register_lane(Path(slot), "lane-late", worktree="other-slot3")
        return real(path, inv)

    monkeypatch.setattr(lane_slot.install_gc, "holders", claim_during_plan)
    lane_slot.gc()
    assert install.exists() and not list(gc_setup.glob("*gc-deleting*"))


def test_gc_finishes_interrupted_reservation(slot, gc_setup):
    left = gc_setup / "lane-old.gc-deleting-123"
    left.mkdir()
    (left / "f").write_bytes(b"x")
    lane_slot.gc()
    assert not left.exists()


def test_gc_never_deletes_parent_of_protected_install(slot, gc_setup, monkeypatch):
    """hunt 090-01: an aged namespace dir holding a protected install is kept whole (temp dirs only)."""
    ns = gc_setup / "cx"
    (ns / "owner-test-keep").mkdir(parents=True)
    (ns / "owner-test-keep" / "mc2.exe").write_bytes(b"x")
    (ns / "lane-old").mkdir()
    for p in (ns, ns / "lane-old", ns / "owner-test-keep"):
        os.utime(p, (time.time() - 500 * 3600,) * 2)
    monkeypatch.setattr(lane_slot.install_gc, "process_inventory", lambda: [])
    lane_slot.gc(hours=1)
    assert (ns / "owner-test-keep" / "mc2.exe").exists()
    assert ns.exists()


def test_gc_target_guard_unit(tmp_path):
    root = tmp_path / "inst"
    (root / "pc-lane-01").mkdir(parents=True)
    (root / "ns" / "v0.4c-golden").mkdir(parents=True)
    assert lane_slot.gc_target_unsafe(str(root), str(root))                       # the root itself
    assert lane_slot.gc_target_unsafe(str(tmp_path), str(root))                   # a parent of the root
    assert lane_slot.gc_target_unsafe(str(root / "ns"), str(root))                # contains a protected install
    assert lane_slot.gc_target_unsafe(str(root / "pc-lane-01"), str(root), [str(root / "pc-lane-01" / "x")])
    assert lane_slot.gc_target_unsafe("A:/Games/mc2-opengl", "A:/Games")          # owner path
    assert not lane_slot.gc_target_unsafe(str(root / "pc-lane-01"), str(root))    # plain lane install is fine


def test_protection_keeps_registered_absolute_nested_deploy_path(tmp_path):
    """hunt 090-01: an absolute deploy_lane path is protected as written, so its enclosing dir is kept; an unclaimed sibling still ages out."""
    root = tmp_path / "inst"
    live = root / "cx" / "live"
    live.mkdir(parents=True)
    (root / "cx" / "stale").mkdir()
    entries = [{"name": "some-lane", "worktree": "", "deploy_lane": str(live).replace("\\", "/")}]
    _, _, prot = lane_slot._protection(entries)
    assert lane_slot.norm(str(live)) in prot
    assert lane_slot.gc_target_unsafe(str(root / "cx"), str(root), prot)
    assert lane_slot.gc_target_unsafe(str(live), str(root), prot)
    assert not lane_slot.gc_target_unsafe(str(root / "cx" / "stale"), str(root), prot)


def _fake_slot(slot, tmp_path, monkeypatch, name):
    wt = str(tmp_path / name).replace("\\", "/")
    _git(slot, "worktree", "add", "--detach", wt, lane_slot.PLAY)
    monkeypatch.setattr(lane_slot, "known_slots", lambda: [slot, wt])
    import lane_bg
    import scratch_reap
    monkeypatch.setattr(lane_bg, "reap", lambda name: [])
    monkeypatch.setattr(scratch_reap, "reap_slot", lambda *a, **k: None)
    return wt


def test_release_holds_the_acquire_lock_through_reap_and_prune(slot, tmp_path, monkeypatch):
    import threading
    import build_tokens
    wt = _fake_slot(slot, tmp_path, monkeypatch, "mc2-slot99")
    in_prune, go = threading.Event(), threading.Event()

    def prune(path):
        in_prune.set()
        assert go.wait(10)
        return []
    monkeypatch.setattr(lane_slot, "prune_slot_tree", prune)
    t = threading.Thread(target=lambda: lane_slot.release(wt))
    t.start()
    assert in_prune.wait(10)
    entered = threading.Event()

    def other():
        with build_tokens._queue_lock(Path(slot) / ".git" / "slot-acquire"):
            entered.set()
    o = threading.Thread(target=other)
    o.start()
    assert not entered.wait(0.5), "acquire's lock must be held while release prunes"
    go.set()
    t.join(10)
    assert entered.wait(10)
    o.join(10)


def test_release_alone_prunes_an_aged_build_tree(slot, tmp_path, monkeypatch):
    wt = _fake_slot(slot, tmp_path, monkeypatch, "mc2-slot98")
    with open(Path(slot) / ".git" / "info" / "exclude", "a", encoding="utf-8") as f:
        f.write("build-alltargets/\n")
    tree = Path(wt, "build-alltargets")
    tree.mkdir()
    (tree / "x.obj").write_text("o")
    lane_slot.release(wt)
    assert not tree.exists()


def test_refresh_free_detaches_free_slots_at_the_tip_and_warms_them(slot, monkeypatch):
    """After a main push every FREE slot moves to the new tip and is warmed; a claimed slot is never touched."""
    _git(slot, "switch", "-q", "--detach", lane_slot.NIFTY)
    _git(slot, "commit", "-q", "--allow-empty", "-m", "newer main")
    _git(slot, "branch", "-f", lane_slot.NIFTY, "HEAD")
    _git(slot, "switch", "-q", "--detach", "HEAD~1")
    calls = []
    monkeypatch.setattr(lane_slot, "_start_warm", lambda path, base=None, unit=True: calls.append((path, base)))
    monkeypatch.setattr(lane_slot, "_start_unit_warm", lambda path: calls.append((path, "unit")))
    monkeypatch.setattr(lane_slot, "integration", lambda root=None: lane_slot.NIFTY)
    monkeypatch.setattr(lane_slot, "claimed_worktrees", lambda: set())
    tip = lane_slot.git(slot, "rev-parse", lane_slot.NIFTY)[1]
    assert lane_slot.refresh_free() == [slot]
    assert calls == [(slot, tip), (slot, "unit")]
    calls.clear()
    monkeypatch.setattr(lane_slot, "claimed_worktrees", lambda: {lane_slot.norm(slot)})
    assert lane_slot.refresh_free() == [] and calls == []   # claimed by a lane: left alone


def test_unit_warm_skips_a_never_built_tree_and_builds_an_existing_one_below_normal(tmp_path):
    seen = []
    class P:
        pid = 4242
    popen = lambda argv, **kw: seen.append((argv, kw)) or P()
    assert lane_slot._start_unit_warm(str(tmp_path), popen=popen) is None and seen == []
    tree = tmp_path / lane_slot.UNIT_TREE
    tree.mkdir()
    (tree / "CMakeCache.txt").write_text("x")
    assert lane_slot._start_unit_warm(str(tmp_path), popen=popen) == 4242
    argv, kw = seen[0]
    assert "--compile-cache" in argv and "--run" not in argv and kw["env"]["_MC2_WARM_BUILD"] == "1"
