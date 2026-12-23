"""Keep the harness cursor guard off the real desktop for every test in this directory.

WHY: tests that run the smoke runner against a fake child construct a real CursorGuard, whose
watchdog calls ClipCursor(NULL) every 20 ms and restores the pointer on exit. On a machine a person
is using that takes the mouse from them (owner incident 2026-10-10). MC2_CURSOR_GUARD_OFF=1 makes
smoke_lib.win_input issue no win32 call of any kind.
"""
import os
import sys
import tempfile

sys.path.append(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "scripts"))
import console_child  # noqa: E402

os.environ.update(console_child.scratch_env())   # pytest folders never on C:, also when a check starts pytest without pc_run (12-23: 1.4 GB there)
tempfile.tempdir = None
console_child.quiet_test_git()   # one process per git call in test repos
os.environ["MC2_CURSOR_GUARD_OFF"] = "1"
os.environ["MC2_BUILD_LEDGER"] = "0"   # tests never append to the real state/build-ledger.csv (scripts/build_ledger.py)
os.environ["MC2_NO_CPU_PIN"] = "1"   # lane_merge children never re-pin the test runner's CPUs (same as scripts/tests/conftest.py)
os.environ["MC2_NIGHTLY_GUARD_OPS"] = os.path.join(tempfile.gettempdir(), f"mc2-nightly-guard-test-{os.getpid()}")   # nightly_guard refusals in tests never write the live W135

# Precheck receipts go to a private dir in tests, never to the real A:/Games/mc2-ops/precheck (a mocked git_out once left a forged abc.json there).
# 12-17: lane installs root (smoke_lib.paths LANE_INSTALL_ROOT, A:) -> a private temp dir: gc/ownership tests never see real installs.
os.environ["MC2_LANE_INSTALL_ROOT"] = os.path.join(tempfile.gettempdir(), f"mc2-lane-installs-test-{os.getpid()}")
os.environ["MC2_LANE_SEED"] = os.path.join(tempfile.gettempdir(), f"mc2-lane-seed-test-{os.getpid()}", "_lean-seed")   # absent: the lanes' real seed is never seen
os.environ["MC2_LANE_END_REAP"] = "0"  # lane_slot/make_wt release never reap real lane installs from a test
# scripts/slot_lock.py (12-17 hard slot lock): private lock records / running dir / guard alarms, never the live ops state.
os.environ["MC2_SLOT_LOCK_OPS"] = os.path.join(tempfile.gettempdir(), f"mc2-slot-lock-test-{os.getpid()}")
os.environ["MC2_PRECHECK_RECEIPTS"] = os.path.join(tempfile.gettempdir(), f"mc2-precheck-receipts-test-{os.getpid()}")
# A private host lease file per test process: tests that spawn a fake engine contend with each other, never with the lanes
# (scripts/smoke_lib/host_lease.py raises when a test reaches the real lease without this).
os.environ.setdefault("MC2_HOST_LEASE_PATH", os.path.join(tempfile.gettempdir(), f"mc2-host-lease-test-{os.getpid()}.json"))


def pytest_sessionfinish(session, exitstatus):
    """The private slot-lock dir is this test process's own scratch: remove it."""
    import shutil  # noqa: PLC0415
    shutil.rmtree(os.environ["MC2_SLOT_LOCK_OPS"], ignore_errors=True)
