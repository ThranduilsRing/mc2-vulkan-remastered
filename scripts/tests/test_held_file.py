"""A running game that holds the pdb of a build folder open must not stop the next link there (merge-1223-164852, LNK1201, 12-23)."""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import console_child  # noqa: E402
import held_file  # noqa: E402

pytestmark = pytest.mark.skipif(os.name != "nt", reason="Windows file sharing")

# Holds argv[1] the way dbghelp does (open for read, shared for read and delete, mapped) until stdin closes; `rigid` shares no delete.
HOLDER = """
import ctypes, sys
from ctypes import wintypes as w
k = ctypes.WinDLL("kernel32", use_last_error=True)
k.CreateFileW.restype = k.CreateFileMappingW.restype = w.HANDLE
k.CreateFileW.argtypes = [w.LPCWSTR, w.DWORD, w.DWORD, w.LPVOID, w.DWORD, w.DWORD, w.HANDLE]
k.CreateFileMappingW.argtypes = [w.HANDLE, w.LPVOID, w.DWORD, w.DWORD, w.DWORD, w.LPCWSTR]
k.MapViewOfFile.restype = w.LPVOID
k.MapViewOfFile.argtypes = [w.HANDLE, w.DWORD, w.DWORD, w.DWORD, ctypes.c_size_t]
f = k.CreateFileW(sys.argv[1], 0x80000000, 1 if sys.argv[2:] else 5, None, 3, 0, None)
m = k.CreateFileMappingW(f, None, 2, 0, 0, None)
v = k.MapViewOfFile(m, 4, 0, 0, 0)
print("held" if v else "failed", flush=True)
sys.stdin.read()
print(ctypes.string_at(v, 3).decode(), flush=True)
"""
# What link.exe does with its /pdb: write it anew, LNK1201 when it cannot.
LINK = """
import sys
pdb = sys.argv[-1][5:]
try:
    open(pdb, "wb").write(b"new")
except OSError:
    print("LINK : fatal error LNK1201: error writing to program database '" + pdb + "'")
    sys.exit(1201)
"""


@pytest.fixture
def hold():
    started = []

    def start(path, *how):
        p = subprocess.Popen([sys.executable, "-c", HOLDER, str(path), *how],
                             **console_child.child_kwargs(redirected=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
        started.append(p)
        assert p.stdout.readline().strip() == "held"
        return p
    yield start
    for p in started:
        if p.poll() is None:
            p.communicate(timeout=60)


def link(pdb):
    return subprocess.run([console_child.python_exe()[0], "-S", "-E", str(ROOT / "scripts" / "link_launcher.py"), sys.executable, "-c", LINK, f"/pdb:{pdb}"],
                          **console_child.child_kwargs(redirected=True, capture_output=True, text=True))


def test_a_link_survives_a_program_that_holds_the_old_pdb(tmp_path, hold):
    pdb = tmp_path / "mc2.pdb"
    pdb.write_bytes(b"old")
    game = hold(pdb)
    r = link(pdb)
    assert r.returncode == 0 and pdb.read_bytes() == b"new", r.stdout + r.stderr
    assert f"pid {game.pid}" in r.stdout and len(list(tmp_path.glob("mc2.pdb.held-*"))) == 1
    assert link(pdb).returncode == 0 and list(tmp_path.glob("mc2.pdb.held-*"))    # still held: stays
    assert game.communicate(timeout=60)[0].strip() == "old"                      # the program kept its own pdb and was not stopped
    assert link(pdb).returncode == 0 and [p.name for p in tmp_path.iterdir()] == ["mc2.pdb"]


def test_a_pdb_that_cannot_be_moved_names_its_holder(tmp_path, hold):
    pdb = tmp_path / "mc2.pdb"
    pdb.write_bytes(b"old")
    game = hold(pdb, "rigid")
    r = link(pdb)
    assert r.returncode == 1201 and "HELD FILE" in r.stdout and f"pid {game.pid}" in r.stdout, r.stdout


def test_a_free_pdb_is_no_news(tmp_path):
    pdb = tmp_path / "mc2.pdb"
    assert link(pdb).stdout == "" and link(pdb).stdout == "" and held_file.holders(str(pdb)) == []
