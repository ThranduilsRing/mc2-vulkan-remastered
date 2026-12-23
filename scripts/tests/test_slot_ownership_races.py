"""Slot and pool-root ownership races (lane 790, Astra HIGH #104 #105 #111 #112).

#104 lane_slot.release checked ownership before taking the acquire lock: an acquire in between lost its claim and lock record.
#105 lane_slot.gc reserve re-checked only exact protected paths: a nested deploy path registered after planning did not keep its parent.
#111 make_wt.release took no pool lock: a claim between its state read and its detach was detached and its claim dropped.
#112 make_wt.claim re-entry switched an existing same-name root to the base: a detached study commit was left only in the reflog.

The integration ref is a plain local branch `integ` (MC2_INTEGRATION_REF), standing in for origin/main."""
import os
import subprocess
import sys
import threading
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
import slot_lock  # noqa: E402


def _git(r, *a):
    return console_child.run_console(subprocess.run, ["git", "-C", str(r), *a], check=True, capture_output=True, text=True).stdout.strip()


@pytest.fixture
def pool(tmp_path, monkeypatch):
    """main repo (NIFTY at A, `integ` at B), one lane slot mc2-slot01 and two make_wt pool roots, all detached at NIFTY."""
    r = str(tmp_path / "repo").replace("\\", "/")
    _git(tmp_path, "init", "-q", r)
    for k, v in (("user.email", "t@t"), ("user.name", "t")):
        _git(r, "config", k, v)
    Path(r, "a.txt").write_text("A\n")
    _git(r, "add", "a.txt")
    _git(r, "commit", "-qm", "A")
    _git(r, "branch", "-M", lane_slot.NIFTY)
    _git(r, "branch", lane_slot.PLAY)
    _git(r, "switch", "-qc", "integ")
    Path(r, "a.txt").write_text("B\n")
    _git(r, "commit", "-qam", "B")
    _git(r, "switch", "-q", "--detach", lane_slot.NIFTY)
    slot = str(tmp_path / "mc2-slot01").replace("\\", "/")
    _git(r, "worktree", "add", "--detach", slot, lane_slot.NIFTY)
    roots = [str(tmp_path / f"wt-pool-{n:02d}").replace("\\", "/") for n in (1, 2)]
    monkeypatch.setenv("MC2_INTEGRATION_REF", "integ")
    monkeypatch.setenv("MC2_LANE_REGISTRY_PATH", str(tmp_path / "reg.json"))
    monkeypatch.setenv("MC2_LANE_END_REAP", "0")
    monkeypatch.setattr(lane_slot, "MAIN_ROOT", r)
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", [slot])
    monkeypatch.setattr(lane_slot, "RETIRING_SLOTS", [])
    monkeypatch.setattr(lane_slot, "known_slots", lambda: [slot])
    monkeypatch.setattr(lane_slot.slot_lock, "MERGE_SLOTS", ())
    monkeypatch.setattr(lane_slot, "STRAY_DIR", str(tmp_path / "stray"))
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=100 * 2**30))   # never the live drive
    monkeypatch.setattr(lane_slot, "SCRATCH", str(tmp_path / "scratch"))
    monkeypatch.setattr(lane_slot, "INSTALLS", str(tmp_path / "inst").replace("\\", "/"))
    monkeypatch.setattr(lane_slot, "LANE_INSTALLS", str(tmp_path / "inst").replace("\\", "/"))
    monkeypatch.setattr(lane_slot, "prune_slot_tree", lambda p: [])
    monkeypatch.setattr(make_wt, "POOL", roots)
    monkeypatch.setattr(make_wt, "OLD_POOL", [])   # never the live old roots
    import scratch_reap
    import lane_bg
    monkeypatch.setattr(scratch_reap, "reap_slot", lambda *a, **k: None)
    monkeypatch.setattr(lane_bg, "reap", lambda *a, **k: [])
    lane_slot._INTEGRATION_CACHE.clear()
    return type("Pool", (), {"root": r, "slot": slot, "roots": roots, "tmp": tmp_path,
                             "sha": staticmethod(lambda ref, at=r: _git(at, "rev-parse", ref))})


def _claimer(path):
    who = lane_slot.claims().get(lane_slot.norm(path))
    return who and who[0]


# ---- #104 lane_slot.release ------------------------------------------------------------------------------------------------------------

def test_release_rechecks_ownership_inside_the_acquire_lock(pool, monkeypatch):
    """An acquire that wins the slot lock between release's state read and its own lock entry keeps its claim and lock record."""
    real = lane_slot._slot_lock

    def racing(who):
        if who == "release":   # what acquire() does inside the same lock: register the claim, write the starting lock record
            lane_registry.register_lane(Path(pool.root), "claude/new-lane", worktree=pool.slot)
            slot_lock.write(pool.slot, "lane", "claude/new-lane", pid="starting")
        return real(who)
    monkeypatch.setattr(lane_slot, "_slot_lock", racing)
    with pytest.raises(SystemExit, match="slot_override_refused"):
        lane_slot.release(pool.slot)
    assert _claimer(pool.slot) == "claude/new-lane"
    assert (slot_lock.read(pool.slot) or {}).get("branch") == "claude/new-lane"


def test_release_of_an_unowned_slot_still_detaches_and_drops(pool):
    _git(pool.slot, "switch", "-qc", "claude/done-lane")
    lane_registry.register_lane(Path(pool.root), "claude/done-lane", worktree=pool.slot)
    lane_slot.release(pool.slot)
    assert _claimer(pool.slot) is None
    assert _git(pool.slot, "rev-parse", "HEAD") == pool.sha("integ")


# ---- #105 lane_slot.gc reserve ---------------------------------------------------------------------------------------------------------

def test_gc_reserve_keeps_the_parent_of_a_nested_deploy_registered_after_planning(pool, monkeypatch):
    inst = lane_slot.INSTALLS
    victim = f"{inst}/cx"
    os.makedirs(f"{victim}/live")
    lane_registry.register_lane(Path(pool.root), "someone", worktree="")

    def planned(entries, hours, dry_run, reserve):
        # gc planned `cx` from an older snapshot; a lane now registers its deploy nested under it, then gc reserves the victim
        lane_registry.register_lane(Path(pool.root), "cx-live-lane", deploy_lane=f"{victim}/live")
        return reserve(victim, "cx", inst)
    monkeypatch.setattr(lane_slot, "_gc", planned)
    assert lane_slot.gc() is None
    assert os.path.isdir(f"{victim}/live")


# ---- #111 make_wt.release --------------------------------------------------------------------------------------------------------------

def test_make_wt_release_holds_the_pool_lock_against_a_concurrent_claim(pool, monkeypatch):
    monkeypatch.setattr(make_wt, "POOL", pool.roots[:1])
    root = make_wt.claim("lane-a")
    make_wt.release(root)                       # lane-a is done: a clean, unclaimed root (a repeated release of it races below)
    real = lane_slot.slot_info
    main = threading.current_thread()
    out = {}

    def concurrent_claim():
        try:
            out["path"] = make_wt.claim("lane-b", base=lane_slot.NIFTY)
        except BaseException as exc:  # noqa: BLE001
            out["error"] = exc

    def racing(path, claimed):
        info = real(path, claimed)
        if threading.current_thread() is main and "thread" not in out:
            out["thread"] = threading.Thread(target=concurrent_claim)
            out["thread"].start()
            out["thread"].join(5)               # without the pool lock the claim completes here, after release read its state
        return info
    monkeypatch.setattr(lane_slot, "slot_info", racing)
    make_wt.release(root)
    out["thread"].join(60)
    assert "error" not in out, out.get("error")
    assert out["path"] == root
    assert _claimer(root) == "lane-b"
    assert _git(root, "rev-parse", "HEAD") == pool.sha(lane_slot.NIFTY)


# ---- #112 make_wt.claim re-entry -------------------------------------------------------------------------------------------------------

def test_claim_reentry_keeps_a_detached_study_commit(pool):
    root = make_wt.claim("study")
    Path(root, "s.txt").write_text("study\n")
    _git(root, "add", "s.txt")
    _git(root, "commit", "-qm", "study")
    head = _git(root, "rev-parse", "HEAD")
    assert make_wt.claim("study") == root
    assert _git(root, "rev-parse", "HEAD") == head
    with pytest.raises(SystemExit, match="no ref holds"):
        make_wt.claim("study", base=lane_slot.NIFTY)
    assert _git(root, "rev-parse", "HEAD") == head
    with pytest.raises(SystemExit, match="no ref holds"):
        make_wt.claim("study", branch="claude/other")
    assert _git(root, "rev-parse", "HEAD") == head
    assert make_wt.claim("study", base=lane_slot.NIFTY, reset_branch=True) == root   # the explicit reset
    assert _git(root, "rev-parse", "HEAD") == pool.sha(lane_slot.NIFTY)


def test_claim_reentry_with_a_new_base_still_moves_a_tree_without_own_commits(pool):
    """lane_finish_check re-claims its baseline root by name with each new base: a tree holding no unreferenced commit still moves."""
    root = make_wt.claim("finish-base-x", base=lane_slot.NIFTY)
    assert make_wt.claim("finish-base-x", base="integ") == root
    assert _git(root, "rev-parse", "HEAD") == pool.sha("integ")


def test_a_hand_out_gets_a_new_number_and_a_renewed_claim_keeps_it(pool, monkeypatch):
    """The number says whose the standing install of the place is (scripts/standing_install.py): only make_wt and lane_slot make one."""
    out = lambda tree: lane_registry.hand_out_of(Path(pool.root), tree)  # noqa: E731
    root = make_wt.claim("lane-a")
    first = out(root)
    lane_registry.register_lane(Path(pool.root), "a-session", worktree=root)
    assert first["name"] == "lane-a" and make_wt.claim("lane-a") == root and out(root) == first
    make_wt.release(root)
    assert out(root)["released"] and make_wt.claim("lane-a") == root and out(root)["number"] != first["number"]
    slot = lane_slot.acquire("claude/one", base="integ", no_warm=True)
    one = out(slot)
    monkeypatch.setenv("MC2_LANE_TTL_SECS", "-1")                                               # a claim that is still good is refused
    assert one["name"] == "claude/one" and lane_slot.acquire("claude/one", no_warm=True) == slot and out(slot) == one
    monkeypatch.delenv("MC2_LANE_TTL_SECS")
    slot_lock.clear(slot)                                                                     # the lane ended
    lane_slot.release(slot)
    assert lane_slot.acquire("claude/two", base="integ", no_warm=True) == slot and out(slot)["name"] == "claude/two" != one["name"]
