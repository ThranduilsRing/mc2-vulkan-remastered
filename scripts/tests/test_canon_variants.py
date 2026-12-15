"""tools/canon_variants/make_table.py: sorted table with computed counts; rejects norm-duplicates and quotes.
Offline; the fixture is 3 rows, the real snapshot is owner-local and never committed."""
from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "canon_variants"))

import make_table as mk  # noqa: E402

FIXTURE = REPO / "tests" / "unit" / "fixtures" / "canon_variants_snapshot.json"


def row(stem="madcat", label="Mad Cat A", bv=1):
    return {"stem": stem, "label": label, "bv": bv}


def test_fixture_builds_sorted_table_with_count():
    text = mk.build_table(json.loads(FIXTURE.read_text(encoding="utf-8")))
    assert text == ("CanonVariants 1\nCount 3\n"
                    "madcat|Mad Cat A|-1\nmadcat|Mad Cat Prime|2000\nowens|Owens A|900\n")


def test_cli_writes_file(tmp_path):
    src = tmp_path / "snap.json"
    out = tmp_path / "table.txt"
    src.write_text(json.dumps([row(label="B"), row(label="A")]), encoding="utf-8")
    assert mk.main(["make_table.py", str(src), str(out)]) == 0
    assert out.read_text(encoding="utf-8") == "CanonVariants 1\nCount 2\nmadcat|A|1\nmadcat|B|1\n"


def test_cli_bad_input_fails_without_output(tmp_path):
    src = tmp_path / "snap.json"
    out = tmp_path / "table.txt"
    src.write_text(json.dumps([row(label='A "x"')]), encoding="utf-8")
    assert mk.main(["make_table.py", str(src), str(out)]) == 1
    assert not out.exists()


@pytest.mark.parametrize("rows", [
    [row(label="Mad Cat"), row(label="MadCat")],       # normalized duplicate
    [row(label='A "x"')],                                # quote
    [row(label="A|B")],                                  # bar
    [row(label="---")],                                  # normalizes to nothing
    [row(bv=-2)],
    [row(bv=1.5)],
    [row(bv=True)],
    [row(stem="MadCat")],
    [row(stem="")],
    [{"stem": "madcat", "label": "A"}],                  # missing bv
    {"stem": "madcat"},                                  # not a list
])
def test_rejects(rows):
    with pytest.raises(ValueError):
        mk.build_table(rows)
