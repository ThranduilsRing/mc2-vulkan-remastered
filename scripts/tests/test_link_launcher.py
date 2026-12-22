"""The link of mc2.exe is not an idle job (12-22): scripts/link_launcher.py and cmake/Mc2LinkPriority.cmake. On 12-21/22 lane links took 60 to 650 s
at idle priority beside busy CPUs, 6 to 9 s alone."""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import configure_ninja  # noqa: E402
import console_child  # noqa: E402

LAUNCHER = str(ROOT / "scripts" / "link_launcher.py")
IDLE, BELOW = 0x40, 0x4000
CHILD = ("import sys; sys.path.insert(0, sys.argv[1]); import console_child as c, os; "
         "print(hex(c.own_class()), c.holds_priority(os.getppid()), sys.argv[2:]); sys.stdout.flush(); print('to stderr', file=sys.stderr); sys.exit(1181)")


@pytest.mark.skipif(os.name != "nt", reason="Windows priority classes")
@pytest.mark.parametrize("start", [IDLE, BELOW])
def test_a_link_runs_below_normal_and_says_so_to_the_sweep(start):
    args = ["@CMakeFiles\\mc2.rsp", "/pdb:a b.pdb", "/MANIFEST:EMBED,ID=1"]
    r = subprocess.run([console_child.python_exe()[0], "-S", "-E", LAUNCHER, sys.executable, "-c", CHILD, str(ROOT / "scripts"), *args],
                       **console_child.child_kwargs(redirected=True, capture_output=True, text=True, creationflags=start))
    assert r.stdout.strip() == f"{hex(BELOW)} True {args}", r.stdout + r.stderr   # the launcher holds the mark lane_pin's sweep reads
    assert r.returncode == 1181 and "to stderr" in r.stderr                       # link.exe's code and messages reach ninja


@pytest.mark.skipif(os.name != "nt", reason="Windows build tree")
@pytest.mark.parametrize("name", ["python.exe", "pythonw.exe"])
def test_cmake_gives_the_targets_a_launcher_with_output(tmp_path, name):
    for n in ("python.exe", "pythonw.exe"):
        (tmp_path / n).write_bytes(b"")
    (tmp_path / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.25)\nproject(t LANGUAGES NONE)\n"
        f"include({(ROOT / 'cmake' / 'Mc2LinkPriority.cmake').as_posix()})\nadd_custom_target(a)\nadd_custom_target(b)\nadd_custom_target(c)\n"
        "mc2_link_priority(a b)\nforeach(t a b c)\nget_property(p TARGET ${t} PROPERTY RULE_LAUNCH_LINK)\nmessage(STATUS \"${t}=<${p}>\")\nendforeach()\n")
    r = subprocess.run([configure_ninja.find_cmake(), "-S", str(tmp_path), "-B", str(tmp_path / "b"), "-G", "Ninja",
                        f"-DCMAKE_MAKE_PROGRAM={configure_ninja.NINJA}", f"-DPython3_EXECUTABLE={(tmp_path / name).as_posix()}"],
                       **console_child.child_kwargs(redirected=True, capture_output=True, text=True))
    want = f'"{(tmp_path / "python.exe").as_posix()}" -S -E "{tmp_path.as_posix()}/scripts/link_launcher.py"'
    assert r.returncode == 0 and f"a=<{want}>" in r.stdout and f"b=<{want}>" in r.stdout and "c=<>" in r.stdout, r.stdout + r.stderr


def test_the_steps_a_build_waits_for_are_wired():
    assert "\nmc2_link_priority(mc2 mclib gameos)\n" in (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
