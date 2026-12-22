"""proc.py: both spawn backends, the inventory and the per-pid / tree kills, with short real Python children (never the game)."""
import os
import subprocess
import sys
import time
import uuid
from concurrent.futures import ThreadPoolExecutor
from types import SimpleNamespace

import pytest
psutil = pytest.importorskip("psutil")

import proc

SLEEP = "import time; time.sleep(600)"
FORKER = ("import subprocess, sys, time\n"
          "c = subprocess.Popen([sys.executable, '-c', %r])\n"
          "print(c.pid, flush=True)\n"
          "time.sleep(600)\n") % SLEEP


def _sleeper(*args):
    p = proc.spawn([sys.executable, "-c", "print('up', flush=True); " + SLEEP, *args], redirected=True, stdout=subprocess.PIPE, text=True)
    assert _line(p) == "up" and proc.pid_alive(p.pid)   # Windows shows no command line for a process that has not started yet
    return p


def _line(p):
    with ThreadPoolExecutor(1) as pool:
        return pool.submit(p.stdout.readline).result(timeout=60).strip()


def _gone(pid):
    for _ in range(600):
        if not proc.pid_alive(pid):
            return True
        time.sleep(0.05)
    return False


def _backends(monkeypatch, windows):
    seen = SimpleNamespace(kwargs=None, calls=[])
    if windows:
        def child_kwargs(*, redirected=False, **extra):
            seen.calls.append((redirected, extra))
            return dict(extra, creationflags=0x08000000)
        fake_console_child = SimpleNamespace(child_kwargs=child_kwargs)
    else:
        def child_kwargs(**_):
            raise AssertionError("the POSIX backend must not consult console_child")
        fake_console_child = SimpleNamespace(child_kwargs=child_kwargs)
    def popen(cmd, **kw):
        seen.kwargs = kw
        return "popen"
    def run(cmd, **kw):
        seen.run = kw
        return "run"
    monkeypatch.setattr(proc, "_is_windows", lambda: windows)
    monkeypatch.setattr(proc, "console_child", fake_console_child)
    monkeypatch.setattr(proc.subprocess, "Popen", popen)
    monkeypatch.setattr(proc.subprocess, "run", run)
    return seen


def test_windows_backend_spawn_and_run_go_through_console_child(monkeypatch):
    seen = _backends(monkeypatch, windows=True)
    assert proc.spawn(["tool.exe", "-s"], redirected=True, cwd="x") == "popen"
    assert seen.calls == [(True, {"cwd": "x"})]
    assert seen.kwargs == {"cwd": "x", "creationflags": 0x08000000}
    assert proc.run(["tool.exe"], redirected=False, timeout=15, capture_output=True) == "run"
    assert seen.calls[1] == (False, {"capture_output": True})
    assert seen.run == {"capture_output": True, "timeout": 15, "creationflags": 0x08000000}


def test_posix_backend_is_a_plain_subprocess_call(monkeypatch):
    seen = _backends(monkeypatch, windows=False)
    assert proc.spawn(["/usr/bin/tool", "-s"], redirected=True, cwd="x") == "popen"
    assert seen.kwargs == {"cwd": "x"}
    assert proc.run(["/usr/bin/tool"], redirected=False, timeout=15) == "run"
    for kwargs in (seen.kwargs, seen.run):
        assert not {"creationflags", "stdin", "stdout", "stderr"} & set(kwargs)


def test_run_captures_the_child_output_on_this_host():
    r = proc.run([sys.executable, "-c", "print('hello')"], redirected=True, capture_output=True, text=True, timeout=60)
    assert (r.returncode, r.stdout.strip()) == (0, "hello")


def test_find_by_name_pid_and_cmdline():
    token = "proc-test-" + uuid.uuid4().hex
    p = _sleeper(token)
    try:
        image = psutil.Process().name()
        hit = proc.find(cmdline=token)
        assert [q.pid for q in hit] == [p.pid]
        assert proc.find(name=image.upper(), cmdline=token.upper()) == hit
        assert proc.find(pid=p.pid, cmdline=token) == hit
        assert proc.find(name="no-such-image-" + token) == [] and proc.find(cmdline=token + "-absent") == []
        assert proc.pid_alive(p.pid) and not proc.pid_alive(-1)
        assert proc.pid_name(p.pid) == image
        assert os.path.samefile(proc.exe_path(hit[0]), sys.executable)
        assert token in proc.command_line(hit[0])
        assert image.casefold() in proc.names()
    finally:
        proc.kill(p.pid)
    assert _gone(p.pid)


def test_command_line_quotes_an_argument_with_a_space():
    process = SimpleNamespace(cmdline=lambda: [sys.executable, "a b"])
    assert '"a b"' in proc.command_line(process)


def test_kill_refuses_an_image_name():
    for bad in ("mc2.exe", "python.exe", None):
        with pytest.raises(TypeError):
            proc.kill(bad)
        with pytest.raises(TypeError):
            proc.kill_tree(bad)
    assert proc.pid_alive(os.getpid())


def test_kill_ends_one_pid_and_reports_a_gone_pid():
    p = _sleeper()
    assert proc.kill(p) is True
    assert _gone(p.pid)
    assert proc.kill(p.pid) is False


def test_kill_tree_takes_the_descendants():
    p = proc.spawn([sys.executable, "-c", FORKER], redirected=True, stdout=subprocess.PIPE, text=True)
    grandchild = int(_line(p))
    assert proc.pid_alive(grandchild)
    try:
        assert proc.kill_tree(p.pid) is True
        assert _gone(grandchild)
    finally:
        proc.kill_tree(p.pid)
        proc.kill(grandchild)
    assert _gone(p.pid)
    assert proc.kill_tree(p.pid) is False


def test_wait_accepts_pids_and_popens():
    p = proc.spawn([sys.executable, "-c", "pass"], redirected=True)
    gone, alive = proc.wait([p], timeout=60)
    assert [q.pid for q in gone] == [p.pid] and alive == []
    assert proc.wait([p.pid]) == ([], [])


def test_inventory_unavailable_is_an_oserror(monkeypatch):
    monkeypatch.setattr(proc, "psutil", None)
    for read in (proc.find, proc.names, lambda: proc.pid_alive(os.getpid()), lambda: proc.pid_name(os.getpid())):
        with pytest.raises(proc.InventoryUnavailable):
            read()
    assert issubclass(proc.InventoryUnavailable, OSError)
    assert proc.run([sys.executable, "-c", "pass"], redirected=True, timeout=60).returncode == 0


def test_failed_inventory_query_is_unavailable(monkeypatch):
    def boom(*_):
        raise psutil.Error("snapshot failed")
    monkeypatch.setattr(proc.psutil, "process_iter", boom)
    with pytest.raises(proc.InventoryUnavailable):
        proc.find(name="mc2.exe")
