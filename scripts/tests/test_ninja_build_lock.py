"""ninja_build.TreeLock: a second build in the same tree waits or exits naming the holder; the lock frees on close."""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import ninja_build  # noqa: E402
import pytest  # noqa: E402

pytestmark = pytest.mark.real_treelock   # tests the real lock (temp-dir roots only)


def test_warm_base_takes_the_tree_lock_before_switching_the_checkout(tmp_path, monkeypatch):
    import pytest
    calls = []
    monkeypatch.setattr(ninja_build.subprocess, "run", lambda *a, **k: calls.append(a[0]) or pytest.fail("git ran while the tree was locked"))
    monkeypatch.setenv("MC2_BUILD_LOCK_WAIT", "0")
    holder = ninja_build.TreeLock(str(tmp_path), "t")
    assert holder.acquire(0)
    try:
        with pytest.raises(SystemExit) as exc:
            ninja_build.warm(str(tmp_path), ["--base", "somebranch"], "t")
        assert "not switching the base" in str(exc.value) and not calls
    finally:
        holder.close()


def test_warm_base_holds_the_lock_while_switching(tmp_path, monkeypatch):
    import subprocess
    seen = []
    monkeypatch.setattr(ninja_build, 'warm_should_yield', lambda: False)

    def fake_run(cmd, **k):
        if "switch" in cmd:
            second = ninja_build.TreeLock(str(tmp_path), "t")
            seen.append(second.acquire(0))   # a second taker must fail while warm holds the lock
            second.close()
        return subprocess.CompletedProcess(cmd, 0, "", "")
    monkeypatch.setattr(ninja_build.subprocess, "run", fake_run)
    monkeypatch.setattr(ninja_build.subprocess, "Popen", lambda *a, **k: type("P", (), {"pid": 1})())
    (tmp_path / "t").mkdir()
    (tmp_path / "t" / "build.ninja").write_text("")
    (tmp_path / "t" / "CMakeCache.txt").touch()
    ninja_build.warm(str(tmp_path), ["--base", "somebranch"], "t")
    assert seen == [False]
    after = ninja_build.TreeLock(str(tmp_path), "t")
    assert after.acquire(0)   # released again once the detached build is launched
    after.close()


def test_warm_yields_to_gate_and_foreground_tickets(monkeypatch):
    import build_tokens
    from smoke_lib import host_lease
    monkeypatch.setattr(host_lease, 'gate_window_blocks', lambda: False)
    from smoke_lib import quiet_lease
    monkeypatch.setattr(quiet_lease, 'active', lambda: {'tag': 'timing'})
    assert ninja_build.warm_should_yield(start=True)
    assert ninja_build.warm_should_yield()
    monkeypatch.setattr(quiet_lease, 'active', lambda: None)
    monkeypatch.setattr(host_lease, 'exclusive_demand', lambda: True)
    assert ninja_build.warm_should_yield(start=True)
    monkeypatch.setattr(host_lease, 'exclusive_demand', lambda: False)
    snapshot = dict(holders=[], waiters=[], demand=[])
    monkeypatch.setattr(build_tokens, 'status', lambda: snapshot)
    assert not ninja_build.warm_should_yield()
    snapshot['holders'] = [dict(pid=os.getpid() + 1, warm=False)]   # a foreground holder alone does not stop a warm: the pool arbitrates
    assert not ninja_build.warm_should_yield()
    snapshot['waiters'] = [dict(pid=os.getpid() + 2, warm=False)]
    assert ninja_build.warm_should_yield()                 # a running warm yields to a foreground waiter
    assert ninja_build.warm_should_yield(start=True)
    snapshot['waiters'] = []
    snapshot['demand'] = [dict(pid=os.getpid() + 3, warm=False)]
    assert ninja_build.warm_should_yield()
    snapshot['demand'] = []
    monkeypatch.setattr(host_lease, 'gate_window_blocks', lambda: True)
    assert ninja_build.warm_should_yield()


def test_warm_monitor_stops_only_its_child_tree(monkeypatch):
    import configure_ninja as config
    calls = []
    class Child:
        pid = 424242
        def __enter__(self): return self
        def __exit__(self, *args): pass
        def wait(self, timeout=None):
            if timeout:
                raise config.subprocess.TimeoutExpired('ninja', timeout)
            return 0
    monkeypatch.setattr(config.subprocess, 'Popen', lambda *a, **k: Child())
    monkeypatch.setattr(config.subprocess, 'run', lambda cmd, **k: calls.append(cmd))
    assert config.under_vcvars('ninja', stop_when=lambda: True) == 75
    assert calls == [['taskkill', '/PID', '424242', '/T', '/F']]


@pytest.mark.parametrize("source", [".", "tests/unit", "tools/tg_import_dump"])
def test_reconfigure_preserves_cached_project(tmp_path, monkeypatch, source):
    import configure_ninja as config
    import provision_deps
    root = tmp_path.as_posix()
    project = root if source == "." else f"{root}/{source}"
    tree = tmp_path / "warm"
    tree.mkdir()
    (tree / "CMakeCache.txt").write_text(f"CMAKE_HOME_DIRECTORY:INTERNAL={project}\n")
    calls = []
    monkeypatch.setattr(provision_deps, "provision", lambda: None)
    monkeypatch.setattr(config, "cache_args", lambda root: [])
    monkeypatch.setattr(config, "cache_cmake_args", lambda root: (["-Dcache=ON"], {}))
    monkeypatch.setattr(config.os.path, "exists", lambda path: True)
    monkeypatch.setattr(config, "under_vcvars", lambda cmd, env: calls.append(cmd) or 0)
    config.configure(root, "warm")
    assert f'-S {project}' in calls[0]
    assert f'-B {root}/warm' in calls[0]
    assert ("-DENABLE_MC2FX=ON" in calls[0]) == (source == ".")
    assert ("-DMC2_PCH=OFF" in calls[0]) == (source == ".")


def test_second_lock_fails_fast_names_holder_then_succeeds_after_close(tmp_path):
    first, second = (ninja_build.TreeLock(str(tmp_path), "t") for _ in range(2))
    assert first.acquire(0)
    assert not second.acquire(0)
    assert "pid " + str(os.getpid()) in second.holder()
    first.close()
    assert second.acquire(0)
    second.close()


def test_warm_base_fails_loudly_when_host_busy(tmp_path, monkeypatch):
    monkeypatch.setattr(ninja_build, 'warm_should_yield', lambda: True)
    monkeypatch.setattr(ninja_build.subprocess, 'run', lambda *a, **k: pytest.fail('checkout changed'))
    with pytest.raises(SystemExit, match='--base was not switched') as exc:
        ninja_build.warm(str(tmp_path), ['--base', 'ref'], 't')
    assert exc.value.code != 0
