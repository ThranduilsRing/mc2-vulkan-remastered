"""scripts/gate_proc.py: the merge gate's process/data helpers are game-owned (decouple 12-17, C-0 item 5).

merge_gate (game) used to import git_bash, run_logged and data_fingerprint_check from tools/lane_merge.py, which moves to the
orchestration repo. These tests pin the cut: the gate imports nothing orchestration-owned, it still loads with lane_merge
unimportable, and lane_merge keeps re-exporting the same objects (its callers and monkeypatching tests are unchanged)."""
import ast
import importlib.util
import os
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT))
import gate_proc  # noqa: E402

#: Module names the orchestration repo owns (seed/paths.txt there); a game gate module importing one couples the repos again.
ORCH_PREFIXES = ("lane_", "merge_run", "merge_queue", "merge_lease", "dispatch", "watchdog", "lint_slots", "main_red_alarm", "make_wt")
GATE_MODULES = ("scripts/gate_proc.py", "scripts/merge_gate.py", "scripts/gate_wait.py")


def _imports(path):
    tree = ast.parse((ROOT / path).read_text(encoding="utf-8"))
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            yield from (a.name for a in node.names)
        elif isinstance(node, ast.ImportFrom) and node.module:
            yield node.module


@pytest.mark.parametrize("path", GATE_MODULES)
def test_gate_modules_import_nothing_orchestration_owned(path):
    bad = sorted({m for m in _imports(path) if m.split(".")[-1].startswith(ORCH_PREFIXES)})
    assert not bad, f"{path} imports orchestration-owned module(s) {bad}; take game helpers from scripts/gate_proc.py"


def _fresh(name, rel):
    spec = importlib.util.spec_from_file_location(name, ROOT / rel)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def test_merge_gate_loads_without_lane_merge(monkeypatch):
    monkeypatch.setitem(sys.modules, "lane_merge", None)   # import lane_merge -> ImportError
    monkeypatch.setitem(sys.modules, "tools.lane_merge", None)
    mg = _fresh("merge_gate_cut_probe", "scripts/merge_gate.py")
    assert mg.git_bash is gate_proc.git_bash and mg.run_logged is gate_proc.run_logged
    gw = _fresh("gate_wait_cut_probe", "scripts/gate_wait.py")
    cmd = gw.resolve_cmd(["bash", "scripts/check-contracts.sh"])
    assert cmd[1:] == ["scripts/check-contracts.sh"] and (os.name != "nt" or cmd[0] == gate_proc.git_bash())


def test_lane_merge_reexports_the_same_objects():
    from tools import lane_merge as lm
    for name in ("git_bash", "run_logged", "candidate_data_fingerprint", "recorded_data_fingerprint", "differing_stock_parts", "FINGERPRINT_MISSIONS"):
        assert getattr(lm, name) is getattr(gate_proc, name), name


def test_lane_merge_fingerprint_check_honours_its_own_patches(monkeypatch):
    from tools import lane_merge as lm
    monkeypatch.setattr(lm, "candidate_data_fingerprint", lambda root, install=None: ({"digest": "d"}, ""))
    monkeypatch.setattr(lm, "recorded_data_fingerprint", lambda root: {"digest": "d"})
    assert lm.data_fingerprint_check("X") == ("OK", "")
    monkeypatch.setattr(lm, "recorded_data_fingerprint", lambda root: None)
    assert lm.data_fingerprint_check("X") == ("SKIPPED", "no recorded baseline data fingerprint")


def test_gate_proc_fingerprint_check_verdicts():
    fp = {"digest": "a", "inputs": ["x"], "stock_digest": "s"}
    assert gate_proc.data_fingerprint_check("X", fingerprint=lambda r: (fp, ""), baseline=lambda r: fp) == ("OK", "")
    verdict, detail = gate_proc.data_fingerprint_check("X", fingerprint=lambda r: (fp, ""), baseline=lambda r: dict(fp, digest="b", stock_digest="t"))
    assert verdict == "FAIL" and "stock_digest s is not the baseline's t" in detail
    assert gate_proc.data_fingerprint_check("X", fingerprint=lambda r: (None, "no install")) == ("SKIPPED", "no install")


@pytest.mark.parametrize("line", ["FAILED tests/x.py::t", "ERROR: boom", "a.cpp(12): error", "plain progress line", "[runner] [PERF_COUNTER_WARN] x"])
def test_failure_line_matches_lane_precheck(line):
    sys.path.insert(0, str(ROOT / "tools"))
    lane_precheck = pytest.importorskip("lane_precheck")   # orchestration-owned; gone from this repo after the freeze
    assert gate_proc.failure_line(line) == lane_precheck.failure_line(line)
