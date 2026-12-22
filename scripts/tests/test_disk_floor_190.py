"""Brief 190 (A: under its acquire floor must trigger gc and a skip, never DISPATCH-REFUSED) + F-FLOOR-1217."""
import os
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[2]
for _p in (ROOT / "tools", ROOT / "tools" / "ops", ROOT / "tools" / "repo_intel", ROOT / "scripts"):
    if str(_p) not in sys.path:
        sys.path.insert(0, str(_p))

import lane_slot  # noqa: E402
import watchdog as wd  # noqa: E402
import dispatch as dp  # noqa: E402
from test_lane_slot_release import slot, gc_setup, _git  # noqa: E402,F401  (fixtures)

GIB = 2**30
NOW = 1_800_000_000.0


@pytest.fixture
def pc_layout(monkeypatch):
    """The PC as of 12-17: lane installs + worktrees on A:, merge installs + scratch on F:."""
    monkeypatch.delenv("MC2_MIN_FREE_GB", raising=False)
    monkeypatch.setattr(lane_slot, "MIN_FREE_GB", (30, 40, 10))
    monkeypatch.setattr(lane_slot, "LANE_INSTALLS", "A:/mc2-seed")
    monkeypatch.setattr(lane_slot, "MAIN_ROOT", "A:/Games/mc2-main")
    monkeypatch.setattr(lane_slot, "INSTALLS", "D:/mc2-installs")
    monkeypatch.setattr(lane_slot, "SCRATCH", "D:/mc2-tmp")


def test_one_floor_per_root_and_gc_never_below_it(pc_layout):
    assert lane_slot.acquire_floor("A:/mc2-seed") == 40              # max(installs 30, worktrees 40)
    assert lane_slot.acquire_floor("D:/mc2-installs") == lane_slot.SCRATCH_FLOOR_GB
    assert lane_slot.gc_floor("A:/mc2-seed") == 40                   # == the acquire floor on A:
    assert lane_slot.gc_floor("D:/mc2-installs") == 30               # F: unchanged (standing 30 GB floor)


def test_floor_refusal_is_machine_readable(pc_layout, monkeypatch):
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=(35 if str(p).upper().startswith("A:") else 300) * GIB))
    with pytest.raises(SystemExit) as e:
        lane_slot.check_disk_budget()
    msg = str(e.value)
    assert msg.startswith(lane_slot.DISK_FLOOR_PREFIX + " A:") and "under the 40 GiB floor" in msg
    assert lane_slot.DISK_FLOOR_PREFIX == dp.DISK_FLOOR


@pytest.mark.parametrize("free,deleted", [(35, True), (45, False)])
def test_gc_low_disk_matches_the_acquire_floor(slot, gc_setup, monkeypatch, free, deleted):  # noqa: F811
    """A young unmerged install goes only under low-disk: at 35 GiB (under A:'s 40 floor) it is a victim, at 45 it is kept."""
    monkeypatch.setattr(lane_slot, "MIN_FREE_GB", (30, 40, 10))
    Path(slot, "a.txt").write_text("unmerged")
    _git(slot, "commit", "-qam", "unmerged")
    install = gc_setup / "lane-x"
    install.mkdir()
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=free * GIB))
    lane_slot.gc(hours=72)
    assert install.exists() is not deleted


def _q(tmp_path):
    ops = tmp_path / "ops"
    for d in ("queue/ready", "queue/running", "queue/done", "state"):
        (ops / d).mkdir(parents=True, exist_ok=True)
    (ops / "queue" / "ready" / "190-x.md").write_text("branch: claude/x\nclass: impl\nmodel: sonnet\n\n# x\n", encoding="utf-8")
    return dp.Q(ops)


def test_dispatch_disk_floor_skips_without_refusal_and_memos(tmp_path):
    q = _q(tmp_path)
    d = {"brief": {"name": "190-x", "header": {"branch": "claude/x"}, "path": q.ready / "190-x.md"}}
    claims = []
    floor = lambda br: (claims.append(br), (False, "acquire: DISK-FLOOR A: (worktrees) has 35 GiB free, under the 40 GiB floor"))[1]  # noqa: E731
    ok, txt = dp.do_launch(q, d, NOW, claim=floor, start=lambda *a: 1 / 0)
    assert ok is None and txt.startswith(dp.DISK_FLOOR_SKIP) and not q.refused.exists()
    w = (q.ops / "W135-queue.txt").read_text(encoding="utf-8") if (q.ops / "W135-queue.txt").exists() else ""
    assert w.count("SKIPPED 190-x: A: under floor") == 1
    ok, txt = dp.do_launch(q, d, NOW + 60, claim=floor, start=lambda *a: 1 / 0)          # memo: no second claim, no second W135 line
    assert ok is None and len(claims) == 1
    ok, txt = dp.do_launch(q, d, NOW + dp.DISK_FLOOR_S + 1, claim=floor, start=lambda *a: 1 / 0)
    assert len(claims) == 2 and not q.refused.exists()


def test_merge_disk_floor_skips_without_refusal(tmp_path, monkeypatch):
    q = _q(tmp_path)
    released = []
    monkeypatch.setattr(dp.merge_lease, "acquire", lambda *a, **k: (True, {"session": "s1"}))
    monkeypatch.setattr(dp.merge_lease, "release", lambda ops, s: released.append(s))
    ok, txt = dp.do_merge_launch(q, NOW, claim=lambda b: (False, "acquire: DISK-FLOOR A: (installs) has 35 GiB free, under the 40 GiB floor"),
                                 start=lambda *a: 1 / 0, release=lambda s: None)
    assert ok is None and not q.refused.exists() and released == ["s1"]


def test_full_pool_skips_without_refusal_and_memos_the_branch(tmp_path):
    # 12-17 17:10: "claim: all 4 pool roots are busy" wrote DISPATCH-REFUSED, which also idled every merge after a push.
    q = _q(tmp_path)
    d = {"brief": {"name": "190-x", "header": {"branch": "claude/x"}, "path": q.ready / "190-x.md"}}
    full = lambda b: (False, "claim: all 4 pool roots are busy (dirty, claimed or unmerged); run `make_wt.py status`")  # noqa: E731
    ok, txt = dp.do_launch(q, d, NOW, claim=full, claim_pool=full, start=lambda *a: 1 / 0)
    assert ok is None and "pool full" in txt and not q.refused.exists()
    assert dp.busy_branches(q, NOW + 60) == {"claude/x": "pool full"}
    assert dp.busy_branches(q, NOW + dp.BRANCH_BUSY_S + 1) == {}
    assert "SKIPPED 190-x: all pool roots busy" in (q.ops / "W135-queue.txt").read_text(encoding="utf-8")


def test_other_claim_failures_still_refuse(tmp_path):
    q = _q(tmp_path)
    d = {"brief": {"name": "190-x", "header": {"branch": "claude/x"}, "path": q.ready / "190-x.md"}}
    ok, _ = dp.do_launch(q, d, NOW, claim=lambda b: (False, "acquire: no free slot"), start=lambda *a: 1 / 0)
    assert ok is False and q.refused.exists()


def test_watchdog_triggers_on_a_and_reports_each_drive(tmp_path):
    p = wd.Paths(tmp_path)
    trig = wd.install_gc_triggers(floor_of=lambda r: 40 if str(r).upper().startswith("A:") else 30, roots=["D:/mc2-installs", "A:/mc2-seed"])
    assert dict(trig) == {"D:": 40, "A:": 45}   # D: steady-state target 40; A: = floor 40 + 5
    runs = []
    runner = lambda: (runs.append(1), (0, "[lane_slot] gc freed 3.00 GB in 2 dirs"))[1]  # noqa: E731
    wd.act_install_gc(p, NOW, runner=runner, pruner=lambda: 0, drafts=lambda: 0, triggers=trig, frees={"D:": 200, "A:": 200})
    assert wd.act_install_gc(p, NOW + 400, runner=runner, pruner=lambda: 0, drafts=lambda: 0, triggers=trig,
                             frees={"D:": 200, "A:": 46}) == (None, "install gc lease held")          # A: at 46: not low, 30 min lease holds
    ok, txt = wd.act_install_gc(p, NOW + 400, runner=runner, pruner=lambda: 0, drafts=lambda: 2, triggers=trig, frees={"D:": 200, "A:": 35})
    assert ok and "low-disk trigger A:" in txt and "A: free 35" in txt and "D: free 200" in txt and "draft worktrees dropped 2" in txt
    assert len(runs) == 2
