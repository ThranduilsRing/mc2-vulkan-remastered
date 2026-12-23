"""Repo-wide pytest setup: keep the harness cursor guard off the real desktop for every test.

WHY: tests that run the smoke runner against a fake child build a real CursorGuard, whose watchdog calls
ClipCursor(NULL) every 20 ms and restores the pointer, taking the mouse from whoever is using the machine
(owner incident 2026-10-10). MC2_CURSOR_GUARD_OFF=1 makes smoke_lib.win_input issue no win32 call.
The per-folder conftest.py files remain for runs that do not pick up this one.
"""
import os
import tempfile

os.environ["MC2_CURSOR_GUARD_OFF"] = "1"
os.environ["MC2_BUILD_LEDGER"] = "0"   # tests never append to the real state/build-ledger.csv (scripts/build_ledger.py)
# A private host lease file per test process: tests that spawn a fake engine contend with each other, never with the lanes
# (scripts/smoke_lib/host_lease.py raises when a test reaches the real lease without this).
os.environ.setdefault("MC2_HOST_LEASE_PATH", os.path.join(tempfile.gettempdir(), f"mc2-host-lease-test-{os.getpid()}.json"))


# Per-test timeout (300 s; MC2_TEST_TIMEOUT overrides, 0 disables). A hung test stalled a full run for 20 min (2026-10-27).
# pytest-timeout is not installed here, so a watchdog thread dumps stacks, kills the test's child processes (the usual hang is a
# subprocess wait) and raises TimeoutError in the main thread. Mark a test slow with @pytest.mark.timeout(N) to give it N seconds.
import ctypes  # noqa: E402
import faulthandler  # noqa: E402
import subprocess  # noqa: E402
import sys  # noqa: E402
import threading  # noqa: E402

import pytest  # noqa: E402

TEST_TIMEOUT = float(os.environ.get("MC2_TEST_TIMEOUT", "300"))


def pytest_configure(config):
    config.addinivalue_line("markers", "timeout(seconds): per-test timeout override (conftest watchdog)")
    config.addinivalue_line("markers", "writes_mb(n): this test may write n MB (see _writes_little)")


# A test runs some 300 times a day on this PC, so 200 MB in one test is 60 GB a day on the drive. Three tests did that by letting the real picture
# copy or cook run beside what they check (12-23). Counted are the bytes of the test process itself; what a child process writes is not seen.
TEST_WRITE_MB = float(os.environ.get("MC2_TEST_WRITE_MB", "100"))


def _written():
    """Bytes this process has written since its start; None where Windows does not count them."""
    if os.name != "nt":
        return None
    counters = (ctypes.c_ulonglong * 6)()   # reads, writes, other: number, then the same three in bytes
    kernel = ctypes.windll.kernel32
    return counters[4] if kernel.GetProcessIoCounters(ctypes.c_void_p(-1), ctypes.byref(counters)) else None


@pytest.fixture(autouse=True)
def _writes_little(request):
    before = _written()
    yield
    marker = request.node.get_closest_marker("writes_mb")
    limit = float(marker.args[0]) if marker and marker.args else TEST_WRITE_MB
    if before is not None and limit > 0 and (wrote := (_written() - before) / 1e6) > limit:
        pytest.fail(f"this test wrote {wrote:.0f} MB, limit {limit:g}: use small stand-in files, or skip the real copy or cook "
                    "(@pytest.mark.writes_mb(N) if it cannot be less)", pytrace=False)


def _kill_children():
    try:
        import psutil
        for child in psutil.Process().children(recursive=True):
            try:
                child.kill()
            except psutil.Error:
                pass
    except ImportError:
        if os.name == "nt":
            from scripts.verify_background_launch import process_table
            for pid, (ppid, _) in process_table().items():
                if ppid == os.getpid():
                    subprocess.call(["taskkill", "/F", "/T", "/PID", str(pid)],
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def _expire(main_ident, name, seconds, done):
    sys.stderr.write(f"\n[test-timeout] {name} exceeded {seconds:g} s; killing children and interrupting\n")
    faulthandler.dump_traceback(file=sys.stderr, all_threads=True)
    ctypes.pythonapi.PyThreadState_SetAsyncExc(ctypes.c_ulong(main_ident), ctypes.py_object(TimeoutError))
    _kill_children()
    # A blocking call that is neither a child wait nor interruptible (a Python sleep, a lock) never sees the exception: hard-exit.
    if not done.wait(30):
        sys.stderr.write(f"[test-timeout] {name} still stuck 30 s after the interrupt; exiting the run" + chr(10))
        os._exit(3)


@pytest.hookimpl(hookwrapper=True, tryfirst=True)
def pytest_runtest_protocol(item, nextitem):
    marker = item.get_closest_marker("timeout")
    seconds = float(marker.args[0]) if marker and marker.args else TEST_TIMEOUT
    if seconds <= 0 or "pytest_timeout" in sys.modules:
        yield
        return
    done = threading.Event()
    timer = threading.Timer(seconds, _expire, (threading.get_ident(), item.nodeid, seconds, done))
    timer.daemon = True
    timer.start()
    try:
        yield
    finally:
        timer.cancel()
        done.set()

# A private quiet-XTX lease file (scripts/smoke_lib/quiet_lease.py): a test must never see or hold the real one.
os.environ["MC2_QUIET_LEASE_PATH"] = os.path.join(tempfile.gettempdir(), f"mc2-quiet-lease-test-{os.getpid()}.json")


# F-FLOOR-1217: the per-process private paths the conftests point MC2_* at (build tokens, precheck receipts, lane installs, leases...) were
# never removed: hundreds of mc2-*-test-<pid> entries piled up in F:/mc2-tmp. At exit each test process removes the ones named for ITS pid
# directly under the temp dir (and their .lock/.queue.lock siblings); anything else is never touched.
_PRIVATE_VARS = ("MC2_BUILD_TOKEN_DIR", "MC2_BUILD_POOL_FILE", "MC2_BOX_INFRA_STATE", "MC2_BOX_PROOFS", "MC2_LANE_INSTALL_ROOT",
                 "MC2_PRECHECK_RECEIPTS", "MC2_HOST_LEASE_PATH", "MC2_LINT_SLOTS_DIR", "MC2_QUIET_LEASE_PATH")


def own_test_scratch(environ=None, pid=None, tmp=None):
    """-> the paths this test process owns: an MC2_* private path named `*-test-<pid>[.json]` directly under the temp dir, plus lock siblings."""
    environ = os.environ if environ is None else environ
    pid, tmp = pid or os.getpid(), os.path.normcase(os.path.abspath(tmp or tempfile.gettempdir()))
    out = []
    for var in _PRIVATE_VARS:
        p = environ.get(var)
        if not p:
            continue
        p = os.path.abspath(p)
        stem = os.path.basename(p)
        stem = stem[:-5] if stem.endswith(".json") else stem
        if os.path.normcase(os.path.dirname(p)) != tmp or not stem.endswith(f"-test-{pid}"):
            continue
        out += [p, p + ".lock", p + ".queue.lock"]
    return out


def remove_own_test_scratch(paths=None):
    import shutil
    for p in own_test_scratch() if paths is None else paths:
        try:
            if os.path.isdir(p) and not os.path.islink(p):
                shutil.rmtree(p, ignore_errors=True)
            elif os.path.lexists(p):
                os.remove(p)
        except OSError:
            pass


import atexit  # noqa: E402

atexit.register(remove_own_test_scratch)
