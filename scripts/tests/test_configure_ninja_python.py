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


def test_the_compile_launcher_is_never_pythonw(tmp_path, monkeypatch):
    """A board started by a scheduled task runs under pythonw.exe; as the compile launcher that costs two more processes per compile (12-22)."""
    for name in ("python.exe", "pythonw.exe"):
        (tmp_path / name).write_bytes(b"")
    monkeypatch.setattr(configure_ninja, "ensure_cache_server", lambda *a: None)
    monkeypatch.setattr(sys, "executable", str(tmp_path / "pythonw.exe"))
    monkeypatch.setattr(configure_ninja.console_child, "_PY_EXE", [])
    launcher = [a for a in configure_ninja.cache_cmake_args(str(tmp_path))[0] if a.startswith("-DCMAKE_CXX_COMPILER_LAUNCHER=")][0]
    assert launcher.split("=", 1)[1].split(";")[0] == (tmp_path / "python.exe").as_posix()
