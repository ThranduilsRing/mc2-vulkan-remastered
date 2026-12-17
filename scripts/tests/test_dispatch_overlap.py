"""Dispatch no-overlap guard (owner 12-17 14:05: "keep the new lanes running. make sure they don't step on each other"). A brief whose file
set (draft diff + repo paths its brief/plan name) shares a repo file with a live lane or an open READY/CLAIMED tip is skipped; the next brief
launches. Everything runs on a fake git reader and a tmp ops dir: nothing here reads the live git dir, slots, pools, queue or maintools."""
import json
import os
import sys
from datetime import datetime
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
for p in (ROOT / "tools" / "ops", ROOT / "tools", ROOT / "scripts"):
    sys.path.insert(0, str(p))
import console_child  # noqa: E402
import dispatch as dp  # noqa: E402
import slot_lock  # noqa: E402

NOW = datetime(2026, 12, 17, 14, 30).timestamp()   # local afternoon: day WIP limits
TREE = ["GameOS/gameos/vulkan_context.cpp", "GameOS/gameos/vulkan_vfx_island.cpp", "code/mission.cpp", "code/career.cpp",
        "shaders/vulkan/sky.frag.slang", "shaders/vulkan/sky.vert.slang", "tools/mc1_convert/teams.py", "tests/unit/CMakeLists.txt",
        "tools/ops/dispatch.py", "tools/pc_run.py", "CMakeLists.txt"]


class FakeGit:
    """`git diff --name-only origin/main...<ref>` from a dict (missing ref -> rc 128), `ls-tree -r --name-only` from TREE; counts calls."""
    def __init__(self, diffs):
        self.diffs, self.calls = diffs, []

    def __call__(self, args, timeout=60):
        self.calls.append(tuple(args))
        if args[:2] == ["diff", "--name-only"]:
            ref = args[2].split("...", 1)[1]
            return (0, "\n".join(self.diffs[ref]) + "\n") if ref in self.diffs else (128, f"fatal: bad revision '{ref}'")
        if args[:3] == ["ls-tree", "-r", "--name-only"]:
            return 0, "\n".join(TREE) + "\n"
        pytest.fail(f"unexpected git {args}")


def _ops(tmp_path, monkeypatch, alive=lambda pid: True):
    """The test_hard_guards_1217 isolation: tmp ops dir, slot-lock records in it, fake pids, and no process spawn of any kind."""
    ops = tmp_path / "ops"
    for d in ("queue/ready", "queue/running", "queue/done", "state", "plans"):
        (ops / d).mkdir(parents=True)
    monkeypatch.setenv("MC2_SLOT_LOCK_OPS", str(ops))
    monkeypatch.setattr(slot_lock, "pid_alive", alive)
    monkeypatch.setattr(dp, "pid_alive", alive)

    def boom(*a, **k):
        raise AssertionError(f"spawn from a test: {a[:1]}")
    monkeypatch.setattr(dp, "run", boom)
    monkeypatch.setattr(dp.subprocess, "run", boom)
    monkeypatch.setattr(dp.subprocess, "Popen", boom)
    monkeypatch.setattr(console_child, "run_console", boom)
    return ops


def brief(ops, name, body="", branch=None, after="", where="ready", extra=""):
    hdr = f"status: READY\nclass: impl\nbranch: {branch or 'claude/' + name}\n" + (f"after: {after}\n" if after else "") + extra
    (ops / "queue" / where / f"{name}.md").write_text(hdr + "\n" + body + "\nRUN `py -3 tools/ops/dispatch.py finish x` and tools/pc_run.py lint.\n", encoding="utf-8")


def slots():
    return [{"slot": s, "free": True, "retiring": False, "stale": False, "branch": "(detached)"} for s in ("slot03", "slot04", "slot05")]


PIDS = iter(range(7001, 7100))
FREE = iter(f"A:/Games/mc2-slot{n:02d}" for n in range(3, 99))   # fake claim results: the slot-lock records land in the tmp ops dir


def step(ops, git, now=NOW, alive=lambda pid: True):
    return dp.step(ops, "launch", now, slots(), False, alive=alive, claim=lambda b: (True, next(FREE)), start=lambda argv, cwd, log: next(PIDS),
                   release=lambda s: (True, ""), release_lane=lambda s: (True, ""), kill=lambda *a: pytest.fail("kill"), git_read=git)


def running(ops):
    return sorted(f.stem for f in (ops / "queue" / "running").glob("*.md"))


def test_two_overlapping_briefs_never_run_together_and_the_next_one_launches(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    git = FakeGit({"draft/a": ["GameOS/gameos/vulkan_context.cpp", "tests/unit/CMakeLists.txt"],
                   "draft/b": ["GameOS/gameos/vulkan_context.cpp", "code/mission.cpp"],
                   "draft/c": ["code/career.cpp", "tests/unit/CMakeLists.txt"]})   # tests/unit/CMakeLists.txt: append-only, exempt
    brief(ops, "201-render-a", "Draft: draft/a")
    brief(ops, "202-render-b", "Draft: `git show draft/b`.")
    brief(ops, "203-gameplay-c", "draft: draft/c@abc model=opus")
    ok, txt = step(ops, git)
    assert ok and "201-render-a" in txt
    ok, txt = step(ops, git)
    assert ok and "203-gameplay-c" in txt, txt                       # 202 shares vulkan_context.cpp with live 201: skipped, 203 launched
    assert running(ops) == ["201-render-a", "203-gameplay-c"] and (ops / "queue" / "ready" / "202-render-b.md").exists()
    w = (ops / "W135-queue.txt").read_text(encoding="utf-8")
    assert "OVERLAP skipped 202-render-b: overlaps live lane 201-render-a on GameOS/gameos/vulkan_context.cpp" in w
    assert "LAUNCHED 203-gameplay-c" in w and "no overlap" in w
    for k in range(3):                                               # still held while 201 lives; one W135 line, not one per pass
        step(ops, git, now=NOW + 60 * (k + 1))
    assert running(ops) == ["201-render-a", "203-gameplay-c"]
    assert (ops / "W135-queue.txt").read_text(encoding="utf-8").count("OVERLAP skipped 202-render-b") == 1
    (ops / "queue" / "running" / "201-render-a.md").replace(ops / "queue" / "done" / "201-render-a.md")   # 201 finished
    ok, txt = step(ops, git, now=NOW + 600)
    assert ok and "202-render-b" in txt and running(ops) == ["202-render-b", "203-gameplay-c"]


def test_overlap_with_a_ready_tip_skips_named_paths_braces_and_line_anchors(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    (ops / "merge-queue.txt").write_text("READY 12-17 190-sky-tip claude/sky-tip deadbeef12 (summary)\n"
                                         "DONE(abc) 12-17 191-old claude/old cafe123456 (landed)\n", encoding="utf-8")
    git = FakeGit({"deadbeef12": ["shaders/vulkan/sky.vert.slang"], "cafe123456": ["code/career.cpp"]})
    brief(ops, "240-lighting-sky", "Files: shaders/vulkan/sky.{frag,vert}.slang")              # no draft: the named paths are its set
    brief(ops, "241-lighting-anchor", "Fix at A:/Games/mc2-maintools/shaders/vulkan/sky.vert.slang:42 (see plan).")
    (ops / "plans" / "GAMEPLAY-9-1217c.md").write_text("Edit code/career.cpp:10 and code/mission.cpp.\n", encoding="utf-8")
    brief(ops, "242-gameplay-career", "Plan: A:/Games/mc2-ops/plans/GAMEPLAY-9-1217c.md.")       # touches career.cpp: only a DONE line has it
    q = dp.Q(ops)
    fs = dp.FileSets(q, git)
    d = dp.decide(dp.read_queue(q, q.ready), [], slots(), False, 1, False, now=NOW, overlap=fs.check)
    assert d["action"] == "launch" and d["brief"]["name"] == "242-gameplay-career", d
    assert d["skipped"] == ["240-lighting-sky: overlaps READY tip 190-sky-tip on shaders/vulkan/sky.vert.slang",
                            "241-lighting-anchor: overlaps READY tip 190-sky-tip on shaders/vulkan/sky.vert.slang"]
    assert fs.brief_set(d["brief"])[0] == {"code/career.cpp", "code/mission.cpp"}                # plan paths; tool commands are not edits
    assert "1 tip(s) wait to merge" in d["why"]


def test_same_branch_and_after_chains_are_exempt(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    (ops / "merge-queue.txt").write_text("READY 12-17 164-mc1-standins claude/mc1-port 1111111aaa (handback)\n"
                                         "READY 12-17 202-engine-overlay claude/overlay-1217 2222222bbb (handback)\n", encoding="utf-8")
    (ops / "queue" / "done" / "164-mc1-standins.md").write_text("x\n", encoding="utf-8")
    (ops / "queue" / "done" / "202-engine-overlay.md").write_text("x\n", encoding="utf-8")
    git = FakeGit({"1111111aaa": ["tools/mc1_convert/teams.py"], "2222222bbb": ["GameOS/gameos/vulkan_vfx_island.cpp"],
                   "draft/mc1-165": ["tools/mc1_convert/teams.py"], "draft/e220": ["GameOS/gameos/vulkan_vfx_island.cpp"],
                   "draft/other": ["tools/mc1_convert/teams.py"]})
    brief(ops, "160-modding-other", "draft/other", branch="claude/other")
    brief(ops, "165-mc1-turret", "draft/mc1-165", branch="claude/mc1-port", after="164")
    brief(ops, "220-engine-kick", "draft/e220", branch="claude/kick-1217", after="202")
    q = dp.Q(ops)
    fs = dp.FileSets(q, git)
    ready = dp.read_queue(q, q.ready)
    d = dp.decide(ready, [], slots(), False, 2, False, now=NOW, done=dp.done_names(q), overlap=fs.check)
    assert d["brief"]["name"] == "165-mc1-turret" and d["skipped"] == ["160-modding-other: overlaps READY tip 164-mc1-standins on tools/mc1_convert/teams.py"]
    d = dp.decide([b for b in ready if b["name"].startswith("220")], [], slots(), False, 2, False, now=NOW, done=dp.done_names(q), overlap=fs.check)
    assert d["brief"]["name"] == "220-engine-kick"                                               # after: 202 -> 202's own tip is not an overlap


def test_unknown_file_set_launches_only_with_no_live_lane_in_its_area(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    git = FakeGit({"claude/live-1": ["code/mission.cpp"]})
    brief(ops, "210-lighting-live", "", branch="claude/live-1", where="running", extra="pid: 4242\n")
    brief(ops, "250-lighting-vague", "Make it look better.")                                  # no draft, no repo path
    brief(ops, "251-terrain-vague", "Also vague. draft/gone")                                 # named draft ref is missing
    q = dp.Q(ops)
    fs = dp.FileSets(q, git)
    d = dp.decide(dp.read_queue(q, q.ready), dp.read_queue(q, q.running), slots(), False, 0, False, lambda p: True, now=NOW, overlap=fs.check)
    assert d["skipped"][0].startswith("250-lighting-vague: file set unknown (no draft, branch diff or named repo file) and live lane 210-lighting-live")
    assert d["brief"]["name"] == "251-terrain-vague" and "file set unknown (draft/gone unreadable): no live lane in area terrain" in d["why"]


def test_orchestrator_started_lane_in_a_busy_slot_counts_as_live(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    git = FakeGit({"claude/hand-started": ["code/mission.cpp"], "draft/x": ["code/mission.cpp"]})
    brief(ops, "262-gameplay-x", "draft/x")
    q = dp.Q(ops)
    sl = slots() + [{"slot": "slot06", "free": False, "retiring": False, "stale": False, "branch": "claude/hand-started"}]
    d = dp.decide(dp.read_queue(q, q.ready), [], sl, False, 0, False, now=NOW, overlap=dp.FileSets(q, git).check)
    assert d["action"] == "idle" and d["skipped"] == ["262-gameplay-x: overlaps live lane slot06 (claude/hand-started) on code/mission.cpp"]


def test_one_pass_reads_each_ref_once_and_40_briefs_stay_fast(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    (ops / "merge-queue.txt").write_text("".join(f"READY 12-17 1{i:02d}-tip claude/t{i} {i:02d}abcdef0 (x)\n" for i in range(16)), encoding="utf-8")
    diffs = {f"{i:02d}abcdef0": ["GameOS/gameos/vulkan_context.cpp"] for i in range(16)}
    diffs.update({f"draft/d{i}": ["GameOS/gameos/vulkan_context.cpp"] for i in range(40)})
    git = FakeGit(diffs)
    for i in range(40):
        brief(ops, f"{300 + i}-render-d{i}", f"draft/d{i}")
    q = dp.Q(ops)
    fs = dp.FileSets(q, git)
    for _ in range(3):   # decide_now runs again after a branch-claimed skip: the cache answers
        d = dp.decide(dp.read_queue(q, q.ready), [], slots(), False, 16, False, now=NOW, overlap=fs.check)
        assert d["action"] == "idle" and len(d["skipped"]) == 40
    assert len(git.calls) == len(set(git.calls)) == 40 + 1 + 1   # each draft once, the first tip once (first hit wins), one ls-tree


def test_starvation_alarm_after_two_hours_once_not_per_pass(tmp_path, monkeypatch):
    ops = _ops(tmp_path, monkeypatch)
    brief(ops, "202-render-b", "draft/b")
    q = dp.Q(ops)
    d = {"skipped": ["202-render-b: overlaps live lane 201-render-a on GameOS/gameos/vulkan_context.cpp"], "brief": None}
    alarm = ops / "state" / "guard-alarms" / "lane_overlap_refused.json"
    for k in range(0, 120, 5):          # a pass every 5 min for 2 h: no alarm, one W135 line
        dp.note_overlaps(q, d, NOW + k * 60 - 1)
    assert not alarm.exists()
    dp.note_overlaps(q, d, NOW + 2 * 3600 + 60)
    dp.note_overlaps(q, d, NOW + 2 * 3600 + 360)
    rec = json.loads(alarm.read_text(encoding="utf-8"))
    assert len(rec["hits"]) == 1 and "202-render-b skipped for overlap 121 min" in rec["detail"]
    assert (ops / "W135-queue.txt").read_text(encoding="utf-8").count("OVERLAP skipped 202-render-b") == 1


def test_no_test_reads_the_live_git_dir():
    assert os.environ.get("PYTEST_CURRENT_TEST")
    assert dp.overlap_reader(None) is None   # step() under pytest without an injected reader: no guard, no live git
    fake = FakeGit({})
    assert dp.overlap_reader(fake) is fake
