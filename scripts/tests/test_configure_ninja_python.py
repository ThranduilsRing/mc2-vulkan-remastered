"""configure_ninja names the Python3 interpreter for CMake: under the ClaudeWatch service (LocalSystem) the per-user python is not on
PATH nor in HKLM, so FindPython3 failed and main 70ebdaeac2's verify read an environment gap as a RED build."""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import configure_ninja  # noqa: E402


def test_configure_passes_the_running_interpreter_to_cmake(tmp_path, monkeypatch):
    commands = []
    monkeypatch.setattr(configure_ninja, "find_cmake", lambda: "cmake")
    monkeypatch.setattr(configure_ninja, "under_vcvars", lambda command, env: commands.append(command) or 0)
    configure_ninja.configure(str(tmp_path), "build64-ninja", compile_cache=False)
    assert len(commands) == 1
    assert f"-DPython3_EXECUTABLE={sys.executable}" in commands[0]
