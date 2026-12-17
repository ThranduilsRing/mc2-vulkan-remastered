"""Tests for tools/summary_diff.py: synthetic summaries plus the audit's S177->S179 fixture (skipped when the file is absent)."""
import os
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import summary_diff as sd  # noqa: E402

AUDIT = "E:/mc2-live/proofs/compaction-audit/summaries.md"


def doc(*bodies, start=1):
    out = []
    for i, b in enumerate(bodies, start):
        out.append(f"===== SUMMARY {i} | s.jsonl | 2026-12-11T00:00:00Z =====\n"
                   "This session is being continued from a previous conversation that ran out of context.\n\nSummary:\n" + b)
    return "\n".join(out)


A = "- Look WIP cap: one open branch per look item; after 2 owner rejects no new lane.\n- Box ninja -j30 is killed on sight.\n- VEGETATION-06.2 is on HOLD pending owner approval, tip 49f414558b.\n"


def kinds(lines):
    return [ln.split(": ")[1] for ln in lines]


def run(*bodies, registry=()):
    return sd.run(sd.parse(doc(*bodies)), None, None, list(registry), 20)


def test_identical_summaries_have_no_findings():
    assert run(A, A) == []


def test_dropped_rule_and_vanished_hold():
    b = "- Box ninja -j30 is killed on sight.\n"
    got = run(A, b)
    assert "DROPPED-RULE" in kinds(got) and "HOLD-VANISHED" in kinds(got)
    assert any("VEGETATION-06.2" in ln for ln in got)


def test_changed_number():
    assert any("['2']" in ln for ln in run(A, A.replace("after 2 owner", "after 3 owner")))
    assert any("-j30" in ln for ln in run(A, A.replace("-j30", "-j20")))


def test_sha_swapped_for_same_item():
    b = A.replace("49f414558b", "93fbc1fe80")
    assert "SHA-CHANGED" in kinds(run(A, b))


def test_context_wrapper_is_not_compared():
    a = A + "\nCodebase and user instructions are shown below.\n- NEVER do X always\n"
    assert run(a, A) == []


def test_registry_flags_missing_standing_rule():
    got = run(A, "- Box ninja -j30 is killed on sight.\n", registry=["look wip cap"])
    assert "S2: MISSING-STANDING: look wip cap" in got and not any(ln.startswith("S1: MISSING") for ln in got)


def test_cli_exit_codes(tmp_path, capsys):
    p = tmp_path / "s.md"
    p.write_text(doc(A, A), encoding="utf-8")
    assert sd.main([str(p)]) == 0
    p.write_text(doc(A, "- nothing\n"), encoding="utf-8")
    assert sd.main([str(p)]) == 1
    assert sd.main([str(tmp_path / "nope")]) == 2


@pytest.mark.skipif(not os.path.exists(AUDIT), reason="audit summaries not present")
def test_fixture_s177_to_s179_flags_dropped_look_cap_and_capacity():
    got = sd.run(sd.parse(open(AUDIT, encoding="utf-8", errors="replace").read()), 177, 179, [], 200)
    text = "\n".join(got)
    assert "Look WIP cap" in text and "Capacity" in text


@pytest.mark.skipif(not os.path.exists(AUDIT), reason="audit summaries not present")
def test_fixture_s73_89_chain_has_findings_every_step():
    got = sd.run(sd.parse(open(AUDIT, encoding="utf-8", errors="replace").read()), 73, 89, [], 5)
    assert len({ln.split(":")[0] for ln in got}) >= 4
