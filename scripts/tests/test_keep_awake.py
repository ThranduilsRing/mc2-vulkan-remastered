"""keep_display_on asks Windows for display + system awake on the calling thread and never raises."""
import ctypes
import sys
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from smoke_lib import keep_awake as ka


def test_flags_and_result(monkeypatch):
    seen = []
    fake = SimpleNamespace(kernel32=SimpleNamespace(SetThreadExecutionState=lambda f: seen.append(f) or 1))
    monkeypatch.setattr(ka.sys, "platform", "win32")
    monkeypatch.setattr(ctypes, "windll", fake, raising=False)
    assert ka.keep_display_on() is True
    assert seen == [0x80000003]


def test_failure_is_false(monkeypatch):
    def boom(_):
        raise OSError("no")
    monkeypatch.setattr(ka.sys, "platform", "win32")
    monkeypatch.setattr(ctypes, "windll", SimpleNamespace(kernel32=SimpleNamespace(SetThreadExecutionState=boom)), raising=False)
    assert ka.keep_display_on() is False


def test_non_windows(monkeypatch):
    monkeypatch.setattr(ka.sys, "platform", "linux")
    assert ka.keep_display_on() is False


import os
import pytest
from smoke_lib import child_registry, host_os, nofocus, win_input
import paths


@pytest.mark.parametrize("platform", ["linux", "darwin"])
def test_posix_desktop_is_inert(monkeypatch, platform):
    monkeypatch.setattr(sys, "platform", platform)
    monkeypatch.setattr(host_os.ctypes, "windll", None, raising=False)
    assert host_os.user32() is None
    assert nofocus.startupinfo(True) is None
    assert host_os.keep_display_on() is False
    assert win_input.get_cursor_pos() is None
    assert win_input.set_cursor_pos((1, 2)) is False
    assert paths.executable("mc2.exe") == "mc2"
    assert child_registry.default_registry_dir(Path("/checkout"), platform).is_absolute()


def test_linux_identity_keeps_start_ticks(monkeypatch):
    monkeypatch.setattr(sys, "platform", "linux")
    fields = ["S"] + ["0"] * 18 + ["12345"]
    monkeypatch.setattr(Path, "read_text", lambda self: "42 (a name) " + " ".join(fields))
    monkeypatch.setattr(host_os.os, "readlink", lambda path: "/install/mc2")
    assert host_os.process_create_time(42) == 12345
    assert host_os.image_path(42) == "/install/mc2"


def test_mac_identity_and_process_list(monkeypatch):
    monkeypatch.setattr(sys, "platform", "darwin")
    process = SimpleNamespace(create_time=lambda: 123.5, exe=lambda: "/install/mc2")
    fake = SimpleNamespace(Process=lambda pid: process, Error=OSError,
                           process_iter=lambda attrs: [SimpleNamespace(pid=42, info={"name": "mc2"})])
    monkeypatch.setitem(sys.modules, "psutil", fake)
    assert host_os.process_create_time(42) == 123500000
    assert host_os.image_path(42) == "/install/mc2"
    assert host_os.engine_processes() == [(42, "mc2")]
    assert host_os.engine_processes(exclude={42}) == []


def test_windows_file_lock_prints_a_countdown_and_gives_up(monkeypatch, tmp_path, capsys):
    monkeypatch.setattr(sys, "platform", "win32")
    now = [0.0]
    monkeypatch.setattr(host_os.time, "monotonic", lambda: now[0])
    monkeypatch.setattr(host_os.time, "sleep", lambda s: now.__setitem__(0, now[0] + 5.0))

    def locking(fd, mode, n):
        raise OSError("held")
    monkeypatch.setitem(sys.modules, "msvcrt", SimpleNamespace(LK_NBLCK=1, LK_UNLCK=0, locking=locking))
    with (tmp_path / "queue").open("a+b") as fh:
        with pytest.raises(TimeoutError), host_os.file_lock(fh, bound_s=100.0):
            pass
    lines = capsys.readouterr().err.splitlines()
    assert len(lines) == 3 and lines[0].startswith("[wait] queue lock: held by another process; giving up in 70 s")


@pytest.mark.parametrize("platform", ["linux", "darwin"])
def test_posix_queue_unlocks_on_exception(monkeypatch, tmp_path, platform):
    monkeypatch.setattr(sys, "platform", platform)
    calls = []
    fake = SimpleNamespace(LOCK_EX=1, LOCK_UN=2, flock=lambda fh, op: calls.append(op))
    monkeypatch.setitem(sys.modules, "fcntl", fake)
    with (tmp_path / "queue").open("a+b") as fh:
        with pytest.raises(ValueError), host_os.file_lock(fh):
            raise ValueError("body failed")
    assert calls == [1, 2]


@pytest.mark.skipif(sys.platform != "win32", reason="Real Windows process identity and startup API")
def test_windows_real_identity_and_nonactivating_startup():
    assert child_registry.pid_alive(os.getpid())
    assert child_registry.process_create_time(os.getpid()) > 0
    assert child_registry.image_path(os.getpid()).endswith(".exe")
    assert host_os.startupinfo().wShowWindow == 7
    assert host_os.startupinfo(True).wShowWindow == 4
    assert paths.executable("mc2") == "mc2.exe"
