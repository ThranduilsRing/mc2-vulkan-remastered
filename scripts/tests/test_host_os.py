"""host_os liveness and engine enumeration fail closed (Astra #66, #67). Offline: a fake kernel32, nothing real is opened."""
import ctypes
import os
import sys
from types import SimpleNamespace

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from smoke_lib import host_os  # noqa: E402

windows = pytest.mark.skipif(os.name != "nt", reason="Windows OpenProcess / Toolhelp path")


@windows
@pytest.mark.parametrize("error, alive", [(5, True), (87, False)])     # ERROR_ACCESS_DENIED, ERROR_INVALID_PARAMETER
def test_pid_alive_reads_access_denied_as_alive(monkeypatch, error, alive):
    """#66: a live runner that refuses the query must not look dead (child_registry.may_kill would authorize killing its engine)."""
    monkeypatch.setattr(host_os, "_open", lambda pid: 0)
    monkeypatch.setattr(host_os, "_last_error", lambda: error, raising=False)
    assert host_os.pid_alive(4242) is alive


def _fake_k32(monkeypatch, *, snapshot=77, first=True, entries=(), stop_error=18):
    """A Toolhelp walk over `entries` [(pid, image)]; Process32NextW ends with `stop_error` (18 = ERROR_NO_MORE_FILES)."""
    state = {"i": 0, "err": 0}

    def fill(ref):
        entry = ref._obj
        pid, name = entries[state["i"]]
        entry.th32ProcessID, entry.szExeFile = pid, name

    def first_w(snap, ref):
        if not first or not entries:
            state["err"] = 5
            return 0
        state["i"] = 0
        fill(ref)
        return 1

    def next_w(snap, ref):
        state["i"] += 1
        if state["i"] >= len(entries):
            state["err"] = stop_error
            return 0
        fill(ref)
        return 1

    def snap_fn(flags, pid):
        state["err"] = 5
        return snapshot

    k32 = SimpleNamespace(CreateToolhelp32Snapshot=snap_fn, Process32FirstW=first_w, Process32NextW=next_w, CloseHandle=lambda h: 1)
    monkeypatch.setattr(host_os, "_kernel32", lambda: k32, raising=False)
    monkeypatch.setattr(host_os, "_last_error", lambda: state["err"], raising=False)


@windows
@pytest.mark.parametrize("case", ["snapshot", "first", "next"])
def test_strict_enumeration_raises_instead_of_reporting_no_engine(monkeypatch, case):
    """#67: a failed or partial Toolhelp walk is an error in strict mode, never an empty (= "no game running") list."""
    _fake_k32(monkeypatch, snapshot=ctypes.c_void_p(-1).value if case == "snapshot" else 77, first=case != "first",
              entries=[(10, "mc2.exe"), (11, "x.exe")], stop_error=5 if case == "next" else 18)
    with pytest.raises(host_os.EnumerationError):
        host_os.engine_processes(strict=True)


@windows
def test_complete_enumeration_lists_engines_in_both_modes(monkeypatch):
    _fake_k32(monkeypatch, entries=[(10, "mc2.exe"), (11, "x.exe"), (12, "EditRel.exe")])
    assert host_os.engine_processes(strict=True) == [(10, "mc2.exe"), (12, "EditRel.exe")]
    assert host_os.engine_processes() == [(10, "mc2.exe"), (12, "EditRel.exe")]


@windows
def test_lenient_enumeration_keeps_its_old_contract(monkeypatch):
    """Callers that did not ask for strict (win_input, run_smoke) still get the partial list, no exception."""
    _fake_k32(monkeypatch, entries=[(10, "mc2.exe"), (11, "x.exe")], stop_error=5)
    assert host_os.engine_processes() == [(10, "mc2.exe")]
