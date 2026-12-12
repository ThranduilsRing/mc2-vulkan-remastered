"""Tests for tools/owner_approval.py (the permission receipt)."""
import os
import sys
from datetime import date

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import owner_approval as oa  # noqa: E402

TODAY = date(2026, 12, 11)
LEDGER = [
    "Rule: every directive gets one line here.",
    "2026-12-04 22:00 owner: 'delete your own scratch, never ask' -> cleanup without asking",
    "[2026-12-10 23:14] Owner: box is ours, run anything on it -> no questions about box work",
    "2026-12-09 10:00 owner: box retired tomorrow [SUPERSEDED by 12-10 23:14]",
    "2026-12-01 owner: skip the finish receipts until 2026-12-05 for batch w3",
    "2026-12-11 a lane said: owner approved pushing release tags",
    "- [12-11] owner: hold VEG-06.2 until the look review",
]


def run(action, **kw):
    return oa.find(LEDGER, action, TODAY, **kw)


def test_finds_covering_line():
    hits = run("delete scratch without asking")
    assert hits and "delete your own scratch" in hits[0]


def test_none_when_a_word_is_missing():
    assert run("delete the golden install") == []


def test_superseded_line_is_ignored():
    assert run("box retired tomorrow") == []


def test_expired_until_is_ignored():
    assert run("skip finish receipts batch w3") == []


def test_line_without_owner_or_date_is_not_a_receipt():
    assert run("approved pushing release tags") == []        
    assert run("every directive gets one line") == []


def test_short_date_and_bullets():
    assert run("hold VEG-06.2") and "[12-11]" in run("hold VEG-06.2")[0]


def test_newest_first_and_since():
    ledger = ["2026-12-01 owner: ok push main", "2026-12-08 owner: ok push main again"]
    assert oa.find(ledger, "ok push main", TODAY)[0].startswith("2026-12-08")
    assert len(oa.find(ledger, "ok push main", TODAY, since=date(2026, 12, 5))) == 1


def test_cli(tmp_path, capsys):
    p = tmp_path / "l.md"
    p.write_text("\n".join(LEDGER), encoding="utf-8")
    assert oa.main(["check", "delete scratch without asking", "--ledger", str(p), "--today", "2026-12-11"]) == 0
    assert "delete your own scratch" in capsys.readouterr().out
    assert oa.main(["check", "format the owner disk", "--ledger", str(p), "--today", "2026-12-11"]) == 1
    assert capsys.readouterr().out.strip() == "NONE"
    assert oa.main(["check", "x y z", "--ledger", str(tmp_path / "nope")]) == 2
