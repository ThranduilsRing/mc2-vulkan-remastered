"""Tests for tools/contact_vis_count.py (GAMEPLAY-04.1 CONTACT_VIS verdict). Stdlib + pytest only.

Run:
  py -3 -B -m pytest tools/test_contact_vis_count.py -q -p no:cacheprovider
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import contact_vis_count as cvc  # noqa: E402


def row(part, t, raw, shown, dist=900.0, rng=1000.0):
    return f"noise [CONTACT_VIS v1] part={part} t={t:.2f} raw={raw} shown={shown} dist={dist:.0f} range={rng:.0f}\n"


def run(lines, **kw):
    approaches = cvc.count(lines, **kw)
    return approaches, cvc.verdict(approaches)[0]


def test_clean_approach_passes_and_reports_first_distance():
    lines = [row(7, 10.0, 1, 1, 990, 1000), row(7, 14.0, 2, 2, 400), row(7, 40.0, 0, 2), row(7, 43.0, 0, 0)]
    approaches, result = run(lines)
    assert result == "PASS"
    assert len(approaches) == 1
    a = approaches[0]
    assert (a.model_ups, a.first_raw, a.first_shown, a.first_dist, a.first_range) == (1, 10.0, 10.0, 990.0, 1000.0)


def test_model_popping_inside_an_approach_fails():
    # LOS flicker the hold failed to absorb: the model comes up three times within 60 s.
    lines = [row(3, 0.0, 2, 2), row(3, 1.0, 1, 1), row(3, 2.5, 2, 2), row(3, 3.6, 1, 1), row(3, 5.0, 2, 2)]
    approaches, result = run(lines)
    assert result == "FAIL"
    assert approaches[0].model_ups == 3


def test_raw_flicker_with_steady_shown_passes():
    # Raw flips every LOS gap (rows print), the shown model stays up: one model-up, PASS.
    lines = [row(5, 0.0, 1, 1)] + [row(5, 2.0 + i * 0.5, 2 if i % 2 == 0 else 1, 2) for i in range(40)]
    approaches, result = run(lines)
    assert result == "PASS"
    assert approaches[0].model_ups == 1
    assert approaches[0].raw_changes >= 39


def test_reapproach_after_gap_is_a_new_approach_and_short_gap_is_not():
    lines = [row(9, 0.0, 2, 2), row(9, 10.0, 0, 2), row(9, 12.0, 0, 0),
             row(9, 12.5, 2, 2),                       # 2.5 s after raw went 0: same approach, second model-up
             row(9, 20.0, 0, 2), row(9, 22.0, 0, 0),
             row(9, 30.0, 2, 2)]                       # 10 s gap: new approach
    approaches, result = run(lines)
    assert [a.start for a in approaches] == [0.0, 30.0]
    assert approaches[0].model_ups == 2 and result == "FAIL"
    approaches, result = run(lines, gap=2.0)            # with a 2 s gap rule the 12.5 s row starts approach 2
    assert len(approaches) == 3 and result == "PASS"


def test_late_first_shown_fails_and_window_limits_counting():
    late = [row(1, 5.0, 1, 0), row(1, 6.5, 1, 1)]
    assert run(late)[1] == "FAIL"
    # Second model-up 70 s into the approach is outside the 60 s window.
    lines = [row(2, 0.0, 2, 2), row(2, 20.0, 1, 1), row(2, 70.0, 2, 2)]
    approaches, result = run(lines)
    assert result == "PASS" and approaches[0].model_ups == 1 and approaches[0].model_ups_total == 2


def test_detected_but_never_shown_fails_and_open_approach_is_not_failed():
    never = [row(4, 5.0, 1, 0), row(4, 10.0, 0, 0)]
    assert run(never)[1] == "FAIL"
    assert run([row(4, 5.0, 1, 0)])[1] == "FAIL"       # log ended mid-approach but the detection row never showed it


def test_same_printed_time_but_later_row_is_late(tmp_path):
    lines = [row(6, 5.0, 1, 0), row(6, 5.0, 1, 1)]
    assert run(lines)[1] == "FAIL"
    log = tmp_path / "n.log"
    log.write_text("".join([row(6, 5.0, 1, 0), row(6, 10.0, 0, 0)]), encoding="utf-8")
    assert cvc.main([str(log)]) == 1


def test_parts_are_independent_and_main_exit_codes(tmp_path):
    log = tmp_path / "stderr.log"
    log.write_text(row(1, 0.0, 2, 2) + row(2, 0.0, 1, 1) + "unrelated\n" + row(2, 3.0, 2, 2), encoding="utf-8")
    assert cvc.main([str(log), "--json", str(tmp_path / "out.json")]) == 0
    assert (tmp_path / "out.json").exists()
    empty = tmp_path / "empty.log"
    empty.write_text("no rows here\n", encoding="utf-8")
    assert cvc.main([str(empty)]) == 2


def test_json_output_aliasing_the_input_log_is_rejected(tmp_path):
    log = tmp_path / "stderr.log"
    text = row(1, 0.0, 2, 2)
    log.write_text(text, encoding="utf-8")
    assert cvc.main([str(log), "--json", str(log)]) == 2
    assert log.read_text(encoding="utf-8") == text
    link = tmp_path / "link.log"
    try:
        os.link(log, link)
    except OSError:
        return
    assert cvc.main([str(log), "--json", str(link)]) == 2
    assert log.read_text(encoding="utf-8") == text
