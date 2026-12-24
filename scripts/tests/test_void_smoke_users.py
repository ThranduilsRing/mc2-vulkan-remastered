"""Tools that start run_smoke and judge its log themselves: a run without a verdict (exit 8, VOID) is never a pass of theirs (12-22)."""
import importlib.util
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, ROOT / path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


@pytest.mark.parametrize("rc,ok", [(0, True), (1, True), (8, False)])
def test_sim_trace_diff_compares_no_trace_of_a_void_run(tmp_path, monkeypatch, rc, ok):
    """1 stays allowed: a smoke that fails on something else still has a whole trace."""
    tool = load("sim_trace_diff_void", "tools/sim_trace_diff.py")
    (tmp_path / "mc2_01.log").write_text("[DT] 1\n", encoding="utf-8")
    out = f"[runner] artifacts: {tmp_path}\n" + ("[runner] VOID: the card was taken\n" if rc == 8 else "")
    monkeypatch.setattr(tool.subprocess, "run", lambda *a, **k: subprocess.CompletedProcess(a, rc, out, ""))
    if ok:
        assert tool._run_smoke(tmp_path / "mc2.exe", "mc2_01", 20) == tmp_path
    else:
        with pytest.raises(tool.SetupError, match="VOID: the card was taken"):
            tool._run_smoke(tmp_path / "mc2.exe", "mc2_01", 20)
