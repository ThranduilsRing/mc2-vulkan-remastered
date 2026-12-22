"""Checker selftests that also require the CURRENT game source to pass ("not green on current tree").

A C++ or shader change can turn them red, so scripts/contracts-cache-inputs.txt (source_contracts) selects this module for such a diff.
They sat in test_board_selftests, which costs 100 s and was not selected: 841dd92045 passed its merge gate and turned main red (12-21).
"""
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from scripts import console_child

# Each selftest is a windowless console child (spelled out per call so the launch and caller scanners see it).
OPTS = dict(cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=600, env={**os.environ, "PYTHONUTF8": "1"})


def _assert_pass(result):
    assert result.returncode == 0, result.stdout + result.stderr


def test_cpu_gpu_cogating_selftest():
    _assert_pass(subprocess.run([sys.executable, "scripts/check-cpu-gpu-cogating.py", "--selftest"], **OPTS, **console_child.child_kwargs(redirected=True)))


def test_input_capture_visibility_selftest():
    _assert_pass(subprocess.run([sys.executable, "scripts/check-input-capture-visibility.py", "--selftest"], **OPTS, **console_child.child_kwargs(redirected=True)))


def test_terrain_daylight_selftest():
    _assert_pass(subprocess.run([sys.executable, "scripts/check-terrain-daylight-constants.py", "--self-test"], **OPTS, **console_child.child_kwargs(redirected=True)))


def test_res_aspect_selftest():
    _assert_pass(subprocess.run([sys.executable, "scripts/check-res-aspect-contract.py", "--self-test"], **OPTS, **console_child.child_kwargs(redirected=True)))


def test_order_gate_selftest():
    _assert_pass(subprocess.run([sys.executable, "scripts/check-order-gate-coverage.py", "--self-test"], **OPTS, **console_child.child_kwargs(redirected=True)))


def test_object_mvp_currency_selftest():
    _assert_pass(subprocess.run([sys.executable, "scripts/check-object-mvp-currency.py", "--selftest"], **OPTS, **console_child.child_kwargs(redirected=True)))
