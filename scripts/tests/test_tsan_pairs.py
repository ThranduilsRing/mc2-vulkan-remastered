"""tools/tsan_pairs.py: dedupes TSan data races to (write site, read site) pairs, orders writer first, folds census lines."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import tsan_pairs as tp

FIX = Path(__file__).parent / "fixtures" / "tsan_report_sample.txt"


def test_dedupe_orders_writer_first_and_counts_other_kinds():
    races, others = tp.parse_reports(FIX.read_text(), "mc2_24")
    assert len(races) == 2
    pairs = tp.dedupe(races)
    assert len(pairs) == 1
    p = pairs[0]
    assert p["count"] == 2 and p["missions"] == {"mc2_24"}
    assert p["a"][2] == "code/mission_update.cpp:1176" and p["b"][2] == "code/gametacmap.cpp:182"
    assert p["a"][0] == "write" and p["b"][0] == "read"
    assert others == {"lock-order-inversion (potential deadlock) mc2_24": 1}


def test_census_and_markdown():
    log = ('[SIM_OVERLAP v1] VIOLATION kind=owner site=Foo::bar count=1\n'
           '[SIM_OVERLAP v1] VIOLATION census site="kind=owner Foo::bar" count=40\n')
    census = tp.parse_census(log)
    assert census == {"kind=owner Foo::bar": 40}
    md = tp.render_md("T", [], {}, census, ["x"])
    assert "None: no data-race report" in md and "`kind=owner Foo::bar` | 40" in md and "18c24e5886" in md


TRUNCATED = ("==================\nWARNING: ThreadSanitizer: data race (pid=1)\n"
             "  Write of size 4 at 0x1 by main thread:\n    #0 f /x/src/code/a.cpp:5 (mc2+0x1)\n")


def test_truncated_race_is_reported_not_dropped(tmp_path):
    races, others = tp.parse_reports(TRUNCATED, "mc2_01")
    assert not races and sum(others.values()) == 1 and next(iter(others)).startswith("incomplete data race")
    rep = tmp_path / "tsan-mc2_01-1.1"
    rep.write_text(TRUNCATED)
    assert tp.main([str(rep), "--md", str(tmp_path / "o.md")]) == 1
    md = (tmp_path / "o.md").read_text()
    assert "INCOMPLETE" in md and "None: no data-race report" not in md
