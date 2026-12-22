"""12-17 12:52-13:31 incident: MC1 lane 163 FINISHED on the shared chain branch claude/mc1-port with 6 commits unpushed and the branch still
checked out in D:/mc2-tmp/wt-pool-01; lane 164 (same branch, after: 163) was skipped 40 min as "branch claimed" while the branch_busy memo
renewed, until the orchestrator pushed, detached and deleted the memo by hand. Guard: dispatch.handoff_branch (finish + branch-claimed acquire).
Isolation (test_hard_guards_1217 pattern): a tmp ops dir, a fake git, injected hooks. No real git, slot, pool tree or maintools is touched."""
import json
import sys
from datetime import datetime
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
for p in (ROOT / "tools" / "ops", ROOT / "tools", ROOT / "scripts"):
    sys.path.insert(0, str(p))
import dispatch as dp  # noqa: E402

T = datetime(2026, 12, 17, 12, 52).timestamp()
BR = "claude/mc1-port"
POOL1 = "D:/mc2-tmp/wt-pool-01"  # drive-path: ok (a string the fake git reports; nothing reads it)
OLD, NEW = "466c89c787aaaa", "58b7728c3fbbbb"
CLAIMED = f"acquire: {BR} is checked out in {POOL1}, which another lane claims (`lane_slot.py status`)"


class FakeGit:
    """worktree list says wt-pool-01 holds the branch until a `checkout --detach`; origin is 6 behind HEAD until a push."""

    def __init__(self, dirty="", push_rc=0, holder=POOL1):
        self.calls, self.dirty, self.push_rc, self.holder, self.origin = [], dirty, push_rc, holder, OLD

    def __call__(self, wt, args, timeout=120):
        self.calls.append((wt, tuple(args)))
        if args[:2] == ["worktree", "list"]:
            out = "worktree A:/Games/mc2-maintools\nHEAD 1\ndetached\n\n"  # drive-path: ok
            if self.holder:
                out += f"worktree {self.holder}\nHEAD {NEW}\nbranch refs/heads/{BR}\n\n"
            return 0, out
        assert wt == self.holder, f"git touched {wt}, not the finished lane's tree"
        if args[0] == "status":
            return 0, self.dirty
        if args[:2] == ["rev-parse", "HEAD"]:
            return 0, NEW + "\n"
        if args[0] == "rev-parse":
            return 0, self.origin + "\n"
        if args[0] == "rev-list":
            return 0, "0\n" if self.origin == NEW else "6\n"
        if args[0] == "push":
            assert not any(a in ("-f", "--force", "--force-with-lease") or a.startswith("+") for a in args), "never force"
            if self.push_rc == 0:
                self.origin = NEW
            return self.push_rc, "" if self.push_rc == 0 else "! [rejected] (non-fast-forward)"
        if args[:2] == ["checkout", "--detach"]:
            self.holder = None
            return 0, ""
        pytest.fail(f"unexpected git {args}")

    def verbs(self):
        return [a[0] for _, a in self.calls]


def _ops(tmp_path, monkeypatch):
    ops = tmp_path / "ops"
    for d in ("ready", "running", "done"):
        (ops / "queue" / d).mkdir(parents=True)
    (ops / "state").mkdir(parents=True)
    monkeypatch.setenv("MC2_SLOT_LOCK_OPS", str(ops))
    monkeypatch.setenv("MC2_DISPATCH_LOGS", str(tmp_path / "logs"))
    monkeypatch.setattr(dp, "pid_alive", lambda pid: False)
    (ops / "queue" / "running" / "163-mc1-settings-briefing-1216.md").write_text(
        f"slot: wt-pool-01\npid: 28068\nstarted: 2026-12-17T12:06:23\nstatus: READY\nbranch: {BR}\nclass: impl\nhost: laptop\n\nlane 163\n", encoding="utf-8")
    (ops / "queue" / "ready" / "164-mc1-vehicle-standins-1216.md").write_text(
        f"status: READY\nbranch: {BR}\nclass: impl\nhost: laptop\nafter: 163\n\nlane 164\n", encoding="utf-8")
    return ops


def _finish(ops, git, monkeypatch):
    monkeypatch.setattr(dp, "real_git", git)   # dispatch.main has no hook argument: the default git is replaced
    assert dp.main(["--ops-dir", str(ops), "finish", "163-mc1-settings-briefing-1216"]) == 0


def _w135(ops):
    return (ops / "W135-queue.txt").read_text(encoding="utf-8")


def test_finish_pushes_detaches_and_frees_the_chain_branch(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    dp.save_meta(dp.Q(ops), branch_busy={BR: {"until": T + 600, "by": POOL1}, "claude/other": {"until": T + 600, "by": "x"}})
    git = FakeGit()
    _finish(ops, git, monkeypatch)
    assert git.verbs().count("push") == 1 and ("checkout", "--detach") in [a[:2] for _, a in git.calls]
    push = next(a for _, a in git.calls if a[0] == "push")
    assert push == ("push", "origin", f"refs/heads/{BR}:refs/heads/{BR}")
    assert git.verbs().index("push") < [a[0] for _, a in git.calls].index("checkout")   # pushed before the detach
    busy = json.loads((ops / "state" / "dispatch.json").read_text(encoding="utf-8"))["branch_busy"]
    assert BR not in busy and "claude/other" in busy
    log = _w135(ops)
    assert "DISPATCH FINISHED 163-mc1-settings-briefing-1216" in log
    assert f"DISPATCH HANDOFF {BR} (163-mc1-settings-briefing-1216 finished): pushed origin {BR} {OLD[:10]}..{NEW[:10]} (6 commit(s))" in log
    assert f"{POOL1} detached" in log and "next 164-mc1-vehicle-standins-1216" in log and "STRANDED" not in log
    assert not (ops / "state" / "guard-alarms" / "lane_branch_stranded.json").exists()
    # the next dispatcher pass sees the branch free: 164 is not skipped as claimed
    q = dp.Q(ops)
    assert BR not in dp.busy_branches(q, T)


def test_dirty_tree_raises_stranded_alarm_and_changes_nothing(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    dp.save_meta(dp.Q(ops), branch_busy={BR: {"until": 10**12, "by": POOL1}})
    git = FakeGit(dirty=" M code/mission.cpp\n")
    _finish(ops, git, monkeypatch)
    assert "push" not in git.verbs() and "checkout" not in git.verbs()
    alarm = json.loads((ops / "state" / "guard-alarms" / "lane_branch_stranded.json").read_text(encoding="utf-8"))
    assert POOL1 in alarm["detail"] and "dirty tree" in alarm["detail"]
    assert "GUARD LANE_BRANCH_STRANDED" in _w135(ops) and "HANDOFF" not in _w135(ops)
    assert BR in json.loads((ops / "state" / "dispatch.json").read_text(encoding="utf-8"))["branch_busy"]   # memo left as it was


def test_rejected_push_raises_stranded_alarm_and_never_detaches(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    git = FakeGit(push_rc=1)
    _finish(ops, git, monkeypatch)
    assert git.verbs().count("push") == 1 and "checkout" not in git.verbs()   # one plain push, no force retry, no detach
    alarm = json.loads((ops / "state" / "guard-alarms" / "lane_branch_stranded.json").read_text(encoding="utf-8"))
    assert POOL1 in alarm["detail"] and "push failed" in alarm["detail"]


def test_branch_claimed_acquire_hands_off_and_launches_164_in_the_same_pass(tmp_path, monkeypatch):
    """The incident replay: 163 already in done/ (finished before this guard), its tree still holds the branch. The 12:54 pass found the
    branch claimed and memoed it; now the pass hands the branch off and the re-claim launches 164."""
    ops = _ops(tmp_path, monkeypatch)
    run = ops / "queue" / "running" / "163-mc1-settings-briefing-1216.md"
    run.replace(ops / "queue" / "done" / run.name)
    git = FakeGit()
    claims, started = [], []

    def claim_pool(branch, name):
        claims.append(name)
        return (False, CLAIMED) if git.holder else (True, "D:/mc2-tmp/wt-pool-04")  # drive-path: ok

    ok, txt = dp.step(ops, "launch", T, [], False, claim=lambda b: pytest.fail("PC claim for a laptop lane"), claim_pool=claim_pool,
                      start=lambda argv, cwd, log: started.append(cwd) or 63520, release=lambda s: (True, "ok"), alive=lambda pid: False,
                      kill=lambda pid: pytest.fail("kill"), in_main=lambda sha: False, git=git)
    assert ok and "launched 164-mc1-vehicle-standins-1216 in wt-pool-04" in txt, txt
    assert claims == ["164-mc1-vehicle-standins-1216"] * 2 and started == ["D:/mc2-tmp/wt-pool-04"]  # drive-path: ok
    log = _w135(ops)
    assert "HANDOFF" in log and "SKIPPED 164" not in log and "REFUSED" not in log
    assert BR not in dp.load_meta(dp.Q(ops)).get("branch_busy", {})


def test_live_lane_or_non_lane_tree_is_never_touched(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    q = dp.Q(ops)
    git = FakeGit()
    ok, txt = dp.handoff_branch(q, BR, T, git)   # 163 is still in running/: its lane owns the branch
    assert ok is None and "running lane 163" in txt and git.calls == []
    (ops / "queue" / "running" / "163-mc1-settings-briefing-1216.md").unlink()
    git = FakeGit(holder="A:/Games/mc2-opengl-src")   # drive-path: ok (the owner's root repo, never a lane tree)
    ok, txt = dp.handoff_branch(q, BR, T, git)
    assert ok is False and "not a lane tree" in txt and git.verbs() == ["worktree"]
    (ops / "queue" / "ready" / "164-mc1-vehicle-standins-1216.md").unlink()
    git = FakeGit()
    ok, txt = dp.handoff_branch(q, BR, T, git)   # no queued brief on the branch (an ordinary lane): nothing pushed or detached
    assert ok is None and git.calls == []


def test_real_git_refuses_from_a_test():
    with pytest.raises(dp.LiveHookFromTest):
        dp.real_git("D:/mc2-tmp/wt-pool-01", ["push", "origin", BR])  # drive-path: ok
