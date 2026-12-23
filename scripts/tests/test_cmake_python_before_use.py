"""The root CMakeLists.txt finds Python for every platform before it runs it (12-22: 1794486986 used Python3_EXECUTABLE 284 lines above the find_package;
Windows had it from cmake/Mc2Vcpkg.cmake, everywhere else the variable was empty and each configure died with "permission denied" on the .py file)."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIND = re.compile(r"find_package\(Python3\b[^)]*\bREQUIRED\b[^)]*\bInterpreter\b[^)]*\)")


def first_use_without_find(text: str) -> int:
    """Line of the first ${Python3_EXECUTABLE} with no find_package(Python3 REQUIRED ... Interpreter) above it outside every if/function block, else 0."""
    depth = 0
    for n, line in enumerate(text.splitlines(), 1):
        code = line.split("#", 1)[0].strip()
        if depth == 0 and FIND.match(code):
            return 0
        if "${Python3_EXECUTABLE}" in code:
            return n
        if re.match(r"(if|function|macro|foreach|while)\s*\(", code):
            depth += 1
        elif re.match(r"end(if|function|macro|foreach|while)\s*\(", code):
            depth -= 1
    return 0


def test_root_finds_python_before_it_runs_it():
    assert first_use_without_find((ROOT / "CMakeLists.txt").read_text(encoding="utf-8")) == 0


def test_the_check_sees_the_fault_of_1222():
    use = 'set(_f "${Python3_EXECUTABLE}" x.py)\n'
    find = "find_package(Python3 REQUIRED COMPONENTS Interpreter)\n"
    assert first_use_without_find(use + find) == 1
    assert first_use_without_find(f"if(WIN32)\n{find}endif()\n{use}") == 4      # one platform only
    assert first_use_without_find("find_package(Python3 COMPONENTS Interpreter)\n" + use) == 2   # may leave it empty
    assert first_use_without_find(f"if(WIN32)\n  x()\nendif()\n{find}{use}") == 0
