"""run_smoke_matrix.py: a matrix with no workload must fail, never print 0/0 passed and exit 0."""
from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_smoke_matrix as rsm  # noqa: E402


def _run(tmp_path, monkeypatch, doc, *extra):
    p = tmp_path / "m.json"
    p.write_text(json.dumps(doc))
    monkeypatch.setattr(sys, "argv", ["run_smoke_matrix.py", str(p), "--dry-run", *extra])
    with pytest.raises(SystemExit) as e:
        rsm.main()
    return e.value.code


@pytest.mark.parametrize("doc", [{"matrix_id": "x"}, {"matrix_id": "x", "entries": []},
                                 {"matrix_id": "x", "entries": "nope"}, {"matrix_id": "x", "entries": [{"no": "id"}]}])
def test_empty_or_missing_workload_exits_nonzero(tmp_path, monkeypatch, doc):
    assert _run(tmp_path, monkeypatch, doc) == 1


def test_nonempty_matrix_is_accepted():
    assert rsm.matrix_entries({"entries": [{"id": "a"}]}) == [{"id": "a"}]
