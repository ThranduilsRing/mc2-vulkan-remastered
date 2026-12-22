"""Tests for tools/brief_lint.py.

Run:
  py -3 -B -m pytest tools/test_brief_lint.py -q -p no:cacheprovider
"""
import importlib.util
import os

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("brief_lint", os.path.join(HERE, "brief_lint.py"))
bl = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(bl)

FULL = "KIND: bug\nREPRO: run smoke X, mech vanishes\nACCEPT: 0 vanished mechs in 3 runs\nKILL: no repro on main after 30 min\n"


def test_complete_bug_brief_is_admitted():
    assert bl.refusals(FULL) == []


@pytest.mark.parametrize("drop,word", [("REPRO", "repro"), ("ACCEPT", "acceptance"), ("KILL", "kill")])
def test_missing_part_is_refused_with_its_name(drop, word):
    text = "".join(l for l in FULL.splitlines(True) if not l.startswith(drop))
    out = bl.refusals(text)
    assert len(out) == 1 and word in out[0]


def test_acceptance_without_a_number_is_refused():
    out = bl.refusals(FULL.replace("0 vanished mechs in 3 runs", "looks right"))
    assert any("acceptance" in m for m in out)


def test_reference_image_counts_as_repro():
    text = "KIND: look\nSee A:/refs/target.png\nACCEPT: 2 of 3 owner picks\nKILL: 3 rounds without a pick\n"
    assert bl.refusals(text) == []


def test_kind_is_inferred_from_the_title_and_other_kinds_are_not_linted():
    assert bl.kind_of("# Fix the crash on load\nbody") == "bug"
    assert bl.refusals("# Fix the crash on load\nbody") != []
    assert bl.refusals("# Merge window W12\nbody") == []
    assert bl.refusals("KIND: merge\nfix crash") == []


def test_waiver_skips_the_refusal():
    assert bl.refusals("KIND: perf\nLINT-WAIVE: continuation, numbers in the parent brief\n") == []


def test_size_warnings():
    assert bl.warnings(FULL) == []
    assert any("DELIVERABLE" in w for w in bl.warnings("DELIVERABLE: a\nDELIVERABLE: b\n"))
    assert any("in order" in w for w in bl.warnings("Walk items in order:"))
    items = "".join(f"{i}. item {i}\n" for i in range(1, 8))
    assert any("numbered items" in w for w in bl.warnings(items))
    paths = " ".join(f"d{i}/sub/f{i}.cpp" for i in range(6))
    assert any("areas" in w for w in bl.warnings(paths))


def test_cli_exit_codes(tmp_path, capsys):
    ok, bad = tmp_path / "ok.md", tmp_path / "bad.md"
    ok.write_text(FULL, encoding="utf-8")
    bad.write_text("KIND: bug\n", encoding="utf-8")
    assert bl.main([str(ok)]) == 0
    assert bl.main([str(bad)]) == 1 and "REFUSED" in capsys.readouterr().out
    assert bl.main([]) == 2


FOREIGN = "KIND: infra\nTest the box fix on claude/box-enforce-1.\n"


def test_foreign_branch_without_fix_under_test_is_refused():
    assert any("FIX UNDER TEST" in r for r in bl.refusals(FOREIGN))
    assert any("FIX UNDER TEST" in r for r in bl.refusals("KIND: infra\nRebase onto box-enforce-1@a9cf3cfd6 first.\n"))
    assert any("FIX UNDER TEST" in r for r in bl.refusals("KIND: review\nUse box release id 20261210-1.\n"))


def test_fix_under_test_waiver_own_branch_and_main_are_admitted():
    assert bl.refusals(FOREIGN + "FIX UNDER TEST: a9cf3cfd6\n") == []
    assert bl.refusals(FOREIGN + "LINT-WAIVE: no fix involved\n") == []
    assert bl.refusals("KIND: infra\nWork on claude/my-lane from origin/main.\n", own_branch="claude/my-lane") == []
    assert bl.refusals("KIND: infra\nBase is origin/main; plain docs lane.\n") == []


def test_foreign_check_stacks_with_bug_requirements():
    r = bl.refusals("KIND: bug\nREPRO: x\nACCEPT: 3 px\nKILL: 30 min\nSee claude/other-lane.\n")
    assert len(r) == 1 and "FIX UNDER TEST" in r[0]

def test_the_orders_own_draft_line_is_not_foreign_work():
    line = "draft: draft/960-mp-queued-moves-start-together-1222@384753b76116 model=astra at=2026-12-22T17:33:52Z base=e72befffc698\n"
    assert not bl.names_foreign_work(line)
    assert not bl.names_foreign_work(line.replace("\n", "\r\n"))
    assert bl.names_foreign_work(line + "Start from claude/other-lane-1220.\n")
    assert bl.names_foreign_work(line + "Needs other-lane@384753b76116.\n")
    assert bl.names_foreign_work("draft: claude/other-lane-1220@384753b76116 model=astra\n")
    assert bl.names_foreign_work("See draft/960-mp@384753b76116 for the code.\n")
