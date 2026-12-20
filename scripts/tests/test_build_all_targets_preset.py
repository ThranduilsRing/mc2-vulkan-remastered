"""build_all_targets: a --preset configure still applies the all-targets options (MC2_EDITOR_IN_ALL=ON etc.)."""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import build_all_targets as bat  # noqa: E402


def _configure_cmd(monkeypatch, preset):
    seen = []
    monkeypatch.setattr(bat, "find_cmake", lambda: "cmake")
    monkeypatch.setattr(bat.bd, "run", lambda args, *a, **k: (seen.append(list(args)) or (0, "")))
    assert bat.configure(str(ROOT), preset=preset) == 0
    return seen[0]


def test_preset_configure_enables_editor_in_all(monkeypatch):
    cmd = _configure_cmd(monkeypatch, "msvc-ninja-dev")
    assert "--preset" in cmd
    for opt in bat.EXTRA:
        assert opt in cmd
    assert "-DMC2_EDITOR_IN_ALL=ON" in cmd


def test_clang_nmake_preset_also_gets_extra(monkeypatch):
    cmd = _configure_cmd(monkeypatch, "clang-cl-nmake")
    assert "-DMC2_EDITOR_IN_ALL=ON" in cmd
