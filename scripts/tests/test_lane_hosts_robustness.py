"""lane-hosts-robustness-1: slots and pool worktrees integrate against origin/main, not the dead NIFTY/PLAY pins (12eec0e49).

The integration ref is a plain local branch `integ` here (MC2_INTEGRATION_REF), standing in for origin/main."""
import os
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tools", "repo_intel"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import lane_slot  # noqa: E402
import lane_registry  # noqa: E402
import make_wt  # noqa: E402
import console_child  # noqa: E402


def _git(r, *a):
    return console_child.run_console(subprocess.run, ["git", "-C", str(r), *a], check=True, capture_output=True, text=True).stdout.strip()


@pytest.fixture
def pool(tmp_path, monkeypatch):
    """main repo with a stale PLAY/NIFTY at A, `integ` (stand-in for origin/main) at B, a merged lane branch, two slot worktrees."""
    r = str(tmp_path / "repo").replace("\\", "/")
    _git(tmp_path, "init", "-q", r)
    for k, v in (("user.email", "t@t"), ("user.name", "t")):
        _git(r, "config", k, v)
    Path(r, "a.txt").write_text("A\n")
    _git(r, "add", "a.txt")
    _git(r, "commit", "-qm", "A")
    _git(r, "branch", "-M", lane_slot.NIFTY)
    _git(r, "branch", lane_slot.PLAY)
    _git(r, "switch", "-qc", "claude/merged-lane")
    Path(r, "a.txt").write_text("B\n")
    _git(r, "commit", "-qam", "B")
    _git(r, "branch", "integ")                        # main advanced past the stale pins; the lane is an ancestor of it
    _git(r, "switch", "-q", "--detach", lane_slot.NIFTY)
    slots = []
    for n in (1, 2):
        p = str(tmp_path / f"mc2-slot{n:02d}").replace("\\", "/")
        _git(r, "worktree", "add", "--detach", p, lane_slot.NIFTY)
        slots.append(p)
    monkeypatch.setenv("MC2_INTEGRATION_REF", "integ")
    monkeypatch.setenv("MC2_LANE_REGISTRY_PATH", str(tmp_path / "reg.json"))
    monkeypatch.setattr(lane_slot, "MAIN_ROOT", r)
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", slots)
    monkeypatch.setattr(lane_slot, "RETIRING_SLOTS", [])
    monkeypatch.setattr(lane_slot.slot_lock, "MERGE_SLOTS", ())   # these fixture slots are lane slots (merge-slot designation: test_hard_guards_1217)
    monkeypatch.setattr(lane_slot, "known_slots", lambda: slots)
    monkeypatch.setattr(lane_slot, "STRAY_DIR", str(tmp_path / "stray"))
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=100 * 2**30))   # never the live drive
    monkeypatch.setattr(lane_slot, "strip_stale_excludes", lambda: None)
    monkeypatch.setattr(lane_slot, "slot_install", lambda p: str(tmp_path / "inst"))
    import scratch_reap
    monkeypatch.setattr(scratch_reap, "reap_slot", lambda *a, **k: None)
    return SimpleRepo(r, slots, tmp_path)


class SimpleRepo:
    def __init__(self, root, slots, tmp):
        self.root, self.slots, self.tmp = root, slots, tmp

    def sha(self, ref):
        return _git(self.root, "rev-parse", ref)


def test_merged_means_ancestor_of_the_integration_ref_not_the_stale_pin(pool):
    _git(pool.slots[0], "switch", "-q", "claude/merged-lane")
    assert lane_slot.integration(pool.root) == "integ"
    info = lane_slot.slot_info(pool.slots[0], set())
    assert info["merged"] and lane_slot.is_free(info)
    assert lane_slot.git(pool.root, "merge-base", "--is-ancestor", "claude/merged-lane", lane_slot.PLAY)[0] != 0   # the old rule said False


def test_release_detaches_at_the_integration_tip_and_skips_warm_on_a_busy_host(pool, monkeypatch):
    warmed = []
    monkeypatch.setattr(lane_slot, "_start_warm", lambda p: warmed.append(p))
    monkeypatch.setattr(lane_slot, "host_busy", lambda: True)
    _git(pool.slots[0], "switch", "-q", "claude/merged-lane")
    lane_slot.release(pool.slots[0], warm=True)
    assert lane_slot.git(pool.slots[0], "rev-parse", "HEAD")[1] == pool.sha("integ") != pool.sha(lane_slot.PLAY)
    assert warmed == []
    monkeypatch.setattr(lane_slot, "host_busy", lambda: False)
    lane_slot.release(pool.slots[0], warm=True)
    assert warmed == [pool.slots[0]]


def test_continuing_a_branch_checked_out_in_its_old_slot_reuses_that_slot(pool, monkeypatch):
    _git(pool.slots[1], "switch", "-qc", "claude/continuing")
    Path(pool.slots[1], "a.txt").write_text("C\n")
    _git(pool.slots[1], "commit", "-qam", "unmerged work")           # unmerged, so the slot is not "free" by the merged rule
    path = lane_slot._claim_slot("claude/continuing", None, False)
    assert path == pool.slots[1]                                      # was: picked slot 1, `git switch` failed "already checked out"
    assert lane_slot.git(path, "symbolic-ref", "--short", "HEAD")[1] == "claude/continuing"


def test_continuing_refuses_a_dirty_or_claimed_old_slot_by_name(pool):
    _git(pool.slots[0], "switch", "-qc", "claude/continuing")
    Path(pool.slots[0], "dirty.txt").write_text("x")
    with pytest.raises(SystemExit, match="uncommitted changes"):
        lane_slot._claim_slot("claude/continuing", None, False)
    Path(pool.slots[0], "dirty.txt").unlink()
    lane_registry.register_lane(Path(pool.root), "someone-else", worktree=pool.slots[0])
    with pytest.raises(SystemExit, match="another lane claims"):
        lane_slot._claim_slot("claude/continuing", None, False)


def test_new_branch_starts_at_the_integration_ref(pool):
    path = lane_slot._claim_slot("claude/new-lane", None, False)
    assert lane_slot.git(path, "rev-parse", "HEAD")[1] == pool.sha("integ")


def test_status_prints_the_integration_ref(pool, capsys):
    lane_slot.status()
    out = capsys.readouterr().out
    assert "integration ref: integ" in out


# ---- tools/make_wt.py: the cache-covered pool ------------------------------------------------------------------------------------------

@pytest.fixture
def wt(pool, monkeypatch):
    roots = [str(pool.tmp / f"wt-pool-{n:02d}").replace("\\", "/") for n in (1, 2)]
    monkeypatch.setattr(make_wt, "POOL", roots)
    monkeypatch.setattr(make_wt, "OLD_POOL", [])   # never the live old roots
    return roots


def test_old_pool_roots_are_kept_by_their_lane_never_handed_out_and_retired_when_done(pool, monkeypatch, capsys):
    """12-21: the pool moved with the scratch root. A lane in an old root finishes there; nobody else gets it; retire-old removes it after."""
    old = [str(pool.tmp / "old" / f"wt-pool-{n:02d}").replace("\\", "/") for n in (1, 2)]
    new = [str(pool.tmp / "new" / f"wt-pool-{n:02d}").replace("\\", "/") for n in (11, 12)]
    monkeypatch.setattr(make_wt, "POOL", old)
    monkeypatch.setattr(make_wt, "OLD_POOL", [])
    assert make_wt.claim("lane-a") == old[0] and make_wt.claim("lane-b") == old[1]
    make_wt.release("02")                                              # free, but in the old root
    monkeypatch.setattr(make_wt, "POOL", new)
    monkeypatch.setattr(make_wt, "OLD_POOL", old)
    assert make_wt.claim("lane-c") == new[0]                           # not the free old 02
    assert make_wt.claim("lane-a") == old[0]                           # its own claim still resolves
    capsys.readouterr()
    make_wt.status()
    rows = {ln[:2]: ln for ln in capsys.readouterr().out.splitlines()[2:]}
    assert "lane-a" in rows["01"] and rows["02"].split()[-1] == "no" and "lane-c" in rows["11"]   # dispatch parses yes/no in the free column
    monkeypatch.setattr(make_wt, "_in_use", lambda p: False)
    Path(old[1], "note.txt").write_text("untracked")
    assert make_wt.retire_old(apply=True) == [] and Path(old[1], "note.txt").exists()
    Path(old[1], "note.txt").unlink()
    import _winapi   # `git worktree remove --force` follows a junction (git status hides it when ignored) and empties the folder behind it
    shared, link = pool.tmp / "shared", Path(old[1], "deps")
    shared.mkdir()
    (shared / "keep.txt").write_text("x")
    Path(lane_slot.git(old[1], "rev-parse", "--path-format=absolute", "--git-path", "info/exclude")[1]).write_text("deps\n")
    _winapi.CreateJunction(str(shared), str(link))
    assert make_wt.retire_old(apply=True) == [] and (shared / "keep.txt").exists()
    os.rmdir(link)
    assert make_wt.retire_old() == [old[1]] and Path(old[1]).exists()  # a dry run removes nothing
    assert make_wt.retire_old(apply=True) == [old[1]] and not Path(old[1]).exists() and Path(old[0]).exists()
    make_wt.release("1")
    assert make_wt.retire_old(apply=True) == [old[0]] and not Path(old[0]).exists()


def test_claim_creates_detached_at_integration_and_is_idempotent_per_name(pool, wt):
    a = make_wt.claim("lane-a")
    assert a == wt[0] and lane_slot.git(a, "rev-parse", "HEAD")[1] == pool.sha("integ")
    assert lane_slot.git(a, "symbolic-ref", "-q", "HEAD")[0] != 0      # detached
    assert make_wt.claim("lane-a") == a                                # same name -> same root, no second claim
    b = make_wt.claim("lane-b")
    assert b == wt[1]
    with pytest.raises(SystemExit, match="all 2 pool roots are busy"):
        make_wt.claim("lane-c")


def test_a_new_claim_needs_room_on_the_scratch_drive_but_a_lane_keeps_its_root(pool, wt, monkeypatch):
    a = make_wt.claim("lane-a")
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=25 * 2**30))
    assert make_wt.claim("lane-a") == a
    with pytest.raises(SystemExit, match=lane_slot.DISK_FLOOR_PREFIX):   # the text on which dispatch waits instead of refusing
        make_wt.claim("lane-b")
    assert not Path(wt[1]).exists()


def test_a_branch_from_before_the_pool_gets_a_root_in_which_it_can_build(pool, monkeypatch, capsys):
    """12-22: a laptop lane's old branch in a new root ended in "[sccache] REFUSED": the branch's own configure_ninja.py does not know that root."""
    new = [str(pool.tmp / "new" / f"wt-pool-{n}").replace("\\", "/") for n in (21, 22)]
    old = [str(pool.tmp / "old" / f"wt-pool-{n}").replace("\\", "/") for n in ("11", "12", "01", "02")]
    monkeypatch.setattr(make_wt, "POOL", new)
    monkeypatch.setattr(make_wt, "OLD_POOL", old)
    monkeypatch.setattr(make_wt.configure_ninja, "WT_POOL_FIRST", 21, raising=False)
    for branch, line in (("claude/before", "WT_POOL_DIR = 1"), ("claude/today", "WT_POOL_FIRST = 21   # comment")):
        _git(pool.root, "switch", "-qc", branch, "integ")
        Path(pool.root, "scripts").mkdir(exist_ok=True)
        Path(pool.root, "scripts", "configure_ninja.py").write_text(f"import os\n{line}\n")
        _git(pool.root, "add", "scripts/configure_ninja.py")
        _git(pool.root, "commit", "-qm", branch)
    _git(pool.root, "switch", "-q", "--detach", "integ")
    assert make_wt.claim("lane-today", "claude/today") == new[0]
    assert make_wt.claim("lane-before", "claude/before") == old[0]      # made again when retire-old removed it
    assert make_wt.claim("study-before", base="claude/before") == old[1]
    assert make_wt.claim("lane-before", "claude/before") == old[0]      # its own root again
    assert "WARNING" not in capsys.readouterr().err
    assert make_wt.claim("third-before", base="claude/before") == new[1]   # never 01/02, of a numbering this branch may not know either
    assert "refuses a build there" in capsys.readouterr().err


def test_a_branch_from_a_smaller_pool_gets_a_root_it_knows(pool, monkeypatch, capsys):
    """12-23: the pool went from 8 to 14 roots; a branch from before refuses a build in the six new ones."""
    new = [str(pool.tmp / "new" / f"wt-pool-{n}").replace("\\", "/") for n in (21, 22, 23)]
    monkeypatch.setattr(make_wt, "POOL", new)
    monkeypatch.setattr(make_wt, "OLD_POOL", [])
    monkeypatch.setattr(make_wt.configure_ninja, "WT_POOL_FIRST", 21, raising=False)
    _git(pool.root, "switch", "-qc", "claude/smaller", "integ")
    Path(pool.root, "scripts").mkdir(exist_ok=True)
    Path(pool.root, "scripts", "configure_ninja.py").write_text("import os\nWT_POOL_COUNT = 2   # two\nWT_POOL_FIRST = 21   # comment\n")
    _git(pool.root, "add", "scripts/configure_ninja.py")
    _git(pool.root, "commit", "-qm", "smaller")
    assert [make_wt.claim(f"s{i}", base="claude/smaller") for i in (1, 2)] == new[:2]
    assert "refuses a build there" not in capsys.readouterr().err
    assert make_wt.claim("s3", base="claude/smaller") == new[2]   # better than none, and it says what to do
    assert "refuses a build there" in capsys.readouterr().err


def test_release_frees_the_root_and_keeps_the_tree_for_the_next_claim(pool, wt):
    a = make_wt.claim("lane-a")
    Path(a, "build64-ninja").mkdir()
    Path(a, "build64-ninja", "warm.o").write_text("cached")
    Path(a, "scratch.txt").write_text("untracked")
    with pytest.raises(SystemExit, match="uncommitted changes"):
        make_wt.release(a)
    make_wt.release(a, discard=True)
    assert not Path(a, "scratch.txt").exists()
    assert make_wt.claim("lane-b") == a                                # the freed root is handed out again
    assert make_wt.claim("lane-c") != a


def test_claim_with_branch_continues_an_existing_branch_without_moving_it(pool, wt):
    tip = pool.sha("claude/merged-lane")
    a = make_wt.claim("lane-a", branch="claude/merged-lane")
    assert lane_slot.git(a, "symbolic-ref", "--short", "HEAD")[1] == "claude/merged-lane" and pool.sha("claude/merged-lane") == tip
    assert make_wt.claim("lane-a", branch="claude/merged-lane") == a


def test_release_refuses_a_non_pool_path(pool, wt):
    with pytest.raises(SystemExit, match="not a pool root"):
        make_wt.release(pool.slots[0])


# ---- lane_merge.merge_target / lane_finish_check default base -----------------------------------------------------------------------

def test_merge_target_is_the_integration_ref_not_play_or_nifty(pool):
    import lane_merge
    assert lane_merge.merge_target(pool.root) == pool.sha("integ") != pool.sha(lane_slot.PLAY)
    assert lane_merge.merge_target(pool.root, "claude/merged-lane") == pool.sha("claude/merged-lane")   # explicit base still wins
    import lane_finish_check as finish
    assert finish.default_base(Path(pool.root)) == pool.sha("integ")


def test_merge_target_falls_back_to_the_legacy_chain_when_the_ref_does_not_resolve(pool, monkeypatch):
    import lane_merge
    monkeypatch.setenv("MC2_INTEGRATION_REF", "no-such-ref")
    assert lane_merge.merge_target(pool.root) == pool.sha(lane_slot.NIFTY)


def test_baseline_tree_is_a_cache_covered_pool_root_and_released_after_the_check(pool, wt, monkeypatch, tmp_path):
    import lane_finish_check as finish
    lane_root = tmp_path / "lane-root"
    lane_root.mkdir()
    base = pool.sha("integ")
    first = finish.baseline_tree(lane_root, base)
    assert str(first).replace("\\", "/") == wt[0] and finish.baseline_tree(lane_root, base) == first
    assert lane_slot.git(wt[0], "rev-parse", "HEAD")[1] == base
    import configure_ninja
    monkeypatch.setattr(configure_ninja, "WT_POOL_ROOTS", wt)
    finish.release_baseline(lane_root)
    assert not any(w[0].startswith("finish-base-") for w in lane_slot.claims().values()) and not finish.CLAIMED_BASELINES
    (lane_root / "build-finish-base" / ".git").mkdir(parents=True)     # an existing legacy clone is reused, not replaced
    assert finish.baseline_tree(lane_root, base) == lane_root / "build-finish-base"
