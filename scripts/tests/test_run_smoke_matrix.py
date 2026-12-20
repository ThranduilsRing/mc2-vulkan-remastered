"""Reject matrices that cannot provide any smoke evidence."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_smoke_matrix as matrix


@pytest.mark.parametrize("workload", [{"matrix_id": "x"}, {"matrix_id": "x", "entries": []}])
def test_empty_workload_rejected(monkeypatch, workload):
    monkeypatch.setattr(sys, "argv", ["run_smoke_matrix.py", "fixture"])
    monkeypatch.setattr(matrix, "resolve_matrix_path", lambda _: Path("fixture"))
    monkeypatch.setattr(matrix, "load_matrix", lambda _: workload)
    monkeypatch.setattr(matrix, "run_entry", lambda *args: pytest.fail("must not execute"))
    with pytest.raises(SystemExit) as exc:
        matrix.main()
    assert exc.value.code != 0
