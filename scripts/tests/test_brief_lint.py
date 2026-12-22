"""brief_lint: a non-merge brief must not tell a lane to push (12-14 hardening)."""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import brief_lint as bl  # noqa: E402


def test_push_in_a_lane_brief_is_refused():
    assert any("push" in r for r in bl.refusals("KIND: docs\nDo the thing, then push to origin/main.\n"))
    assert any("push" in r for r in bl.refusals("Push the fix when green.\n"))


def test_never_push_and_merge_briefs_are_allowed():
    assert not bl.refusals("KIND: docs\nCommit locally, never push.\n")
    assert not bl.refusals("KIND: merge\nRebase, gate, then push to main.\n")
    assert not bl.refusals("status: READY\nclass: integration\nPush after the gate.\n")
    assert not bl.refusals("LINT-WAIVE: infra lane\nthen push\n")


def test_pushed_or_pushback_are_not_the_word_push():
    assert not bl.refusals("KIND: docs\nThe pushback and pushed commits are listed.\n")
