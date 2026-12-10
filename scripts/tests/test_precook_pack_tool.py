"""tools/precook_pack.py: the cooker environment and the staging cleanup."""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import precook_pack  # noqa: E402


def _capture(monkeypatch):
    seen = {}

    def run(cmd, env=None, **kw):
        seen["env"] = env
        return subprocess.CompletedProcess(cmd, 0, stdout="ok", stderr="")
    monkeypatch.setattr(precook_pack.subprocess, "run", run)
    return seen


def test_a_base_cook_does_not_inherit_an_exported_mod_deps(monkeypatch, tmp_path):
    monkeypatch.setenv("MC2_MOD_DEPS", "some-mod")
    seen = _capture(monkeypatch)
    precook_pack.run_cooker(tmp_path, tmp_path / "mod_load", tmp_path / "emit", "")
    assert "MC2_MOD_DEPS" not in seen["env"]


def test_a_mod_cook_sets_its_own_deps(monkeypatch, tmp_path):
    monkeypatch.setenv("MC2_MOD_DEPS", "stale")
    seen = _capture(monkeypatch)
    precook_pack.run_cooker(tmp_path, tmp_path / "mod_load", tmp_path / "emit", "mine")
    assert seen["env"]["MC2_MOD_DEPS"] == "mine"
