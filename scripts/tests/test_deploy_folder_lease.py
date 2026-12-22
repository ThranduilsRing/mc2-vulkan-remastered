"""deploy_payload holds the smoke folder lease while it writes into an install, and waits for a live holder instead of overwriting the install."""
import importlib
import json
import os
import subprocess
import sys
import time

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from scripts import console_child, deploy_payload  # noqa: E402

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")

# deploy_payload loads the lease module by whichever import path works for it; the test must redirect THAT module object, never the shared registry.
deploy_lease = deploy_payload._deploy_lease_module()


@pytest.fixture()
def registry(tmp_path, monkeypatch):
    monkeypatch.setattr(deploy_lease, "LEASE_REGISTRY_PATH", tmp_path / "leases.json")
    return tmp_path / "leases.json"


def _foreign_lease(folder):
    deploy_lease.acquire_lease(str(folder), "someone else's smoke")


def test_registry_lock_never_steals_an_old_live_holder(registry, monkeypatch):
    with deploy_lease._registry_lock():
        path = deploy_lease._lock_path()
        os.utime(path, (0, 0))
        monkeypatch.setattr(deploy_lease, "_LOCK_WAIT_SECS", 0)
        with pytest.raises(TimeoutError):
            with deploy_lease._registry_lock():
                pytest.fail("a live lock was stolen")
    with deploy_lease._registry_lock():
        pass


def test_registry_lock_supports_package_import(tmp_path, monkeypatch):
    from pathlib import Path
    from scripts.smoke_lib import deploy_lease as packaged
    monkeypatch.setattr(packaged, "LEASE_REGISTRY_PATH", tmp_path / "packaged.json")
    scripts_dir = Path(__file__).resolve().parents[1]
    monkeypatch.setattr(sys, "path", [p for p in sys.path if Path(p).resolve() != scripts_dir])
    monkeypatch.delitem(sys.modules, "build_tokens", raising=False)
    with packaged._registry_lock():
        pass


def test_a_free_install_is_leased_for_the_deploy_and_released_after(registry, tmp_path):
    install = tmp_path / "install"
    install.mkdir()
    assert deploy_payload.take_folder_lease(str(install), 0)
    assert len(json.loads(registry.read_text(encoding="utf-8"))) == 1
    deploy_payload.release_folder_lease(str(install))
    assert json.loads(registry.read_text(encoding="utf-8")) == {}


def test_a_live_lease_of_another_session_refuses_a_deploy_with_no_wait(registry, tmp_path):
    install = tmp_path / "install"
    install.mkdir()
    _foreign_lease(install)
    with pytest.raises(SystemExit):
        deploy_payload.take_folder_lease(str(install), 0)
    assert len(json.loads(registry.read_text(encoding="utf-8"))) == 1     # the holder's lease is untouched


def test_the_deploy_waits_for_the_holder_and_then_goes_ahead(registry, tmp_path, monkeypatch):
    install = tmp_path / "install"
    install.mkdir()
    _foreign_lease(install)
    bounded_wait = importlib.import_module(deploy_lease.__name__.rsplit('.', 1)[0] + '.bounded_wait')   # alone in its worker nothing loaded it yet
    real_wait = bounded_wait.wait_until
    ticks = []

    def wait_and_release(probe, what, wait_s, *a, **k):
        ticks.append(probe())                                  # still busy now
        deploy_lease.release_lease(str(install))               # the holder finishes
        return real_wait(probe, what, wait_s, *a, **k)

    monkeypatch.setattr(bounded_wait, "wait_until", wait_and_release)
    assert deploy_payload.take_folder_lease(str(install), 30)
    assert ticks and ticks[0] != ""
    deploy_payload.release_folder_lease(str(install))


def test_a_dead_owner_on_this_host_is_taken_over_at_once(registry, tmp_path, monkeypatch):
    install = tmp_path / "install"
    install.mkdir()
    _foreign_lease(install)
    monkeypatch.setattr(deploy_lease, "_pid_alive", lambda pid: False)   # the owner (this test process) is "dead"
    assert deploy_payload.take_folder_lease(str(install), 0)


_OTHER = r'''
import sys
from scripts.smoke_lib import deploy_lease
folder, what = sys.argv[1:3]
if what == "hold":
    deploy_lease.acquire_lease(folder, "missions:mc2_01")
    print("held", flush=True)
    sys.stdin.readline()                 # the test ends this process by closing the pipe
else:
    getattr(deploy_lease, what)(folder)
'''


def _other(registry, folder, what):
    env = dict(os.environ, MC2_DEPLOY_LEASE_PATH=str(registry))
    return subprocess.Popen([sys.executable, "-c", _OTHER, str(folder), what], cwd=ROOT, env=env,
                            **console_child.child_kwargs(redirected=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True))


@pytest.mark.parametrize("what", ["release_lease", "touch_lease"])
def test_another_process_cannot_release_or_refresh_the_lock(registry, tmp_path, what):
    """Until 12-21 any run could drop another run's folder lock: the install under a running game was then free to be redeployed."""
    install = tmp_path / "install"
    install.mkdir()
    deploy_lease.acquire_lease(str(install), "missions:mc2_01")
    before = registry.read_text(encoding="utf-8")
    said = _other(registry, install, what).communicate(timeout=60)[0]
    assert registry.read_text(encoding="utf-8") == before and f"belongs to pid {os.getpid()}" in said
    deploy_lease.release_lease(str(install))
    assert json.loads(registry.read_text(encoding="utf-8")) == {}


def test_the_lock_of_a_killed_run_is_no_longer_held(registry, tmp_path):
    install = tmp_path / "install"
    install.mkdir()
    child = _other(registry, install, "hold")
    try:
        assert child.stdout.readline().strip() == "held"
        assert deploy_lease.held_by_other(str(install))
        deploy_lease.release_lease(str(install))                    # not ours: it stays
        assert deploy_lease.held_by_other(str(install))
    finally:
        child.kill()
        child.communicate(timeout=30)
    assert not deploy_lease.held_by_other(str(install))
    deploy_lease.acquire_lease(str(install), "the next run")        # at once, no wait for the age limit
    assert not deploy_lease.held_by_other(str(install))
    deploy_lease.release_lease(str(install))


def _two_hours_old(registry, **change):
    """The one entry of the registry was last used two hours ago."""
    from datetime import datetime, timedelta, timezone
    reg = json.loads(registry.read_text(encoding="utf-8"))
    entry, = reg.values()
    old = (datetime.now(timezone.utc) - timedelta(hours=2)).strftime("%Y-%m-%dT%H:%M:%SZ")
    entry.update({"last_used_utc": old, **{k: old if v == "old" else v for k, v in change.items()}})
    registry.write_text(json.dumps(reg), encoding="utf-8")


@pytest.mark.skipif(sys.platform != "win32", reason="the owner's start time is only read on Windows; elsewhere the age decides as before")
def test_the_lock_of_a_living_owner_never_expires_by_age(registry, tmp_path):
    """Until 12-22 a run or a deploy of more than 3600 s could lose its install to the next one."""
    install = tmp_path / "install"
    install.mkdir()
    child = _other(registry, install, "hold")
    try:
        assert child.stdout.readline().strip() == "held"
        _two_hours_old(registry)
        assert deploy_lease.held_by_other(str(install))
        with pytest.raises(deploy_lease.LeaseError, match="is busy"):
            deploy_lease.acquire_lease(str(install), "the next run")
    finally:
        child.kill()
        child.communicate(timeout=30)
    deploy_lease.acquire_lease(str(install), "the next run")        # and a dead one's lock is free at once
    deploy_lease.release_lease(str(install))


@pytest.mark.skipif(sys.platform != "win32", reason="the owner's start time is only read on Windows")
def test_a_clock_that_was_set_back_takes_no_lock_from_a_living_owner(registry, tmp_path):
    """The owner then seems to have started after it took the lock, which read as a pid that another program uses again."""
    install = tmp_path / "install"
    install.mkdir()
    child = _other(registry, install, "hold")
    try:
        assert child.stdout.readline().strip() == "held"
        _two_hours_old(registry, acquired_utc="old")
        assert deploy_lease.held_by_other(str(install))
    finally:
        child.kill()
        child.communicate(timeout=30)


@pytest.mark.parametrize("change", [{"acquired_utc": "old", "created": 12345}, {"acquired_utc": "old", "created": None},   # None: an older checkout's entry
                                    {"hostname": "another-pc"}, {"pid": "damaged"}, {"acquired_utc": "damaged"}])
def test_an_old_lock_whose_owner_is_not_known_to_live_expires_as_before(registry, tmp_path, change):
    """A pid that a later process uses again, another PC, a damaged entry: no lock may stay for ever."""
    install = tmp_path / "install"
    install.mkdir()
    child = _other(registry, install, "hold")
    try:
        assert child.stdout.readline().strip() == "held"
        _two_hours_old(registry, **change)
        assert not deploy_lease.held_by_other(str(install))
        deploy_lease.acquire_lease(str(install), "the next run")
        deploy_lease.release_lease(str(install))
    finally:
        child.kill()
        child.communicate(timeout=30)
