"""scripts/slot_lock.py fail-closed guards (lane 790, Astra HIGH #61 #62).

#61: an unreadable queue/running listing, running brief or lock record was read as "absent", so check() let a release/reset through on a
slot a live lane owned. #62: refuse_live_from_test took the first non-dash argument as the git verb, so `-c k=v reset --hard` read verb
`k=v` and a destructive reset of a live slot passed under pytest."""
import os
import sys
from pathlib import Path

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import slot_lock  # noqa: E402

SLOT = "A:/Games/mc2-slot07"   # a slot-shaped name only: every read below goes to the private ops dir under tmp_path
ALIVE = lambda pid: True  # noqa: E731


@pytest.fixture
def ops(tmp_path):
    d = tmp_path / "ops"
    (d / "queue" / "running").mkdir(parents=True)
    return d


def _fail_read(monkeypatch, victim):
    real = Path.read_text

    def read_text(self, *a, **k):
        if self.name == victim:
            raise PermissionError(13, "sharing violation", str(self))
        return real(self, *a, **k)
    monkeypatch.setattr(Path, "read_text", read_text)


def test_confirmed_absence_still_passes(ops):
    assert slot_lock.lane_owner(SLOT, ops, alive=ALIVE) is None
    slot_lock.check(SLOT, None, "release", ops, alive=ALIVE)


def test_unreadable_brief_named_by_a_live_lock_record_owns_the_slot(ops, monkeypatch):
    (ops / "queue" / "running" / "250-lane.md").write_text(f"slot: {SLOT}\npid: 4242\nbranch: claude/lane-250\n", encoding="utf-8")
    slot_lock.write(SLOT, "lane", "claude/lane-250", brief="250-lane", pid="4242", ops=ops)
    _fail_read(monkeypatch, "250-lane.md")
    owner = slot_lock.lane_owner(SLOT, ops, alive=ALIVE)
    assert owner is not None and owner["brief"] == "250-lane"
    with pytest.raises(slot_lock.SlotLocked, match="slot_override_refused"):
        slot_lock.check(SLOT, None, "release", ops, alive=ALIVE)


def test_unreadable_brief_with_no_record_fails_closed(ops, monkeypatch):
    (ops / "queue" / "running" / "251-lane.md").write_text(f"slot: {SLOT}\npid: 4243\nbranch: claude/lane-251\n", encoding="utf-8")
    _fail_read(monkeypatch, "251-lane.md")
    with pytest.raises(slot_lock.SlotLocked, match="cannot be determined"):
        slot_lock.check(SLOT, None, "release", ops, alive=ALIVE)


def test_unlistable_running_dir_fails_closed(ops, monkeypatch):
    real = Path.glob

    def glob(self, pattern):
        if self.name == "running":
            raise PermissionError(13, "access denied", str(self))
        return real(self, pattern)
    monkeypatch.setattr(Path, "glob", glob)
    with pytest.raises(slot_lock.SlotLocked, match="cannot be determined"):
        slot_lock.check(SLOT, None, "release", ops, alive=ALIVE)


def test_unreadable_lock_record_fails_closed(ops, monkeypatch):
    slot_lock.write(SLOT, "lane", "claude/lane-252", brief="", pid="4244", ops=ops)
    _fail_read(monkeypatch, slot_lock.lock_path(SLOT, ops).name)
    with pytest.raises(slot_lock.SlotLocked, match="cannot be determined"):
        slot_lock.check(SLOT, None, "release", ops, alive=ALIVE)


@pytest.fixture
def in_test(monkeypatch):
    monkeypatch.setenv("PYTEST_CURRENT_TEST", "test_slot_lock.py::x")
    monkeypatch.delenv("MC2_SLOT_LIVE_OK", raising=False)


@pytest.mark.parametrize("args", [
    ["-c", "core.autocrlf=false", "reset", "--hard", "origin/main"],
    ["-C", "A:/Games/mc2-slot03", "checkout", "-f", "x"],
    ["--git-dir", "A:/x/.git", "clean", "-fdx"],
    ["--git-dir=A:/x/.git", "--work-tree=A:/x", "switch", "--detach", "y"],
    ["--no-pager", "-c", "a=b", "-c", "c=d", "stash"],
    ["--config-env", "k=ENV", "rebase", "main"],
    ["--some-future-option", "status"],          # unrecognised global option: the verb cannot be known, refuse
])
def test_global_options_never_hide_a_mutation_of_a_live_slot(in_test, args):
    with pytest.raises(slot_lock.SlotLocked, match="slot_test_leak"):
        slot_lock.refuse_live_from_test("A:/Games/mc2-slot03", args)


@pytest.mark.parametrize("args", [["-c", "core.autocrlf=false", "status"], ["--no-pager", "log", "-1"], ["-C", "x", "rev-parse", "HEAD"]])
def test_global_options_before_a_read_still_pass(in_test, args):
    slot_lock.refuse_live_from_test("A:/Games/mc2-slot03", args)
