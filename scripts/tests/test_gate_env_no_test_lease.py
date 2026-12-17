"""12-17 merge-1217-141235/143145/145203: contracts_cache imports run_tools_tests in-process (DepIndex), and run_tools_tests set
MC2_HOST_LEASE_PATH (a private TEST lease file) at import. The merge_gate process then ran tier1 with host_lease.redirected() true: no host
GPU list ('host gate GPU could not be verified (adapter list unreadable)', three merge windows lost) and gate game rows off the real lease.
Importing the test runners must not change the importer's environment; only their main() sets the runner env."""
import os
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import console_child  # noqa: E402

SCRIPTS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
PROBE = ("import os, sys; sys.path.insert(0, sys.argv[1]); import contracts_cache, run_tools_tests, run_scripts_tests, module_test_cache; "
         "from smoke_lib import host_lease; "
         "print('LEASE', os.environ.get('MC2_HOST_LEASE_PATH'), 'CURSOR', os.environ.get('MC2_CURSOR_GUARD_OFF'), 'REDIRECTED', host_lease.redirected())")


def test_importing_the_test_runners_leaves_the_gate_on_the_real_host_lease():
    env = {k: v for k, v in os.environ.items() if k not in ("MC2_HOST_LEASE_PATH", "MC2_CURSOR_GUARD_OFF", "PYTEST_CURRENT_TEST")}
    r = console_child.run_console(subprocess.run, [sys.executable, "-c", PROBE, SCRIPTS], env=env, capture_output=True, text=True, timeout=120)
    assert r.returncode == 0, r.stderr[-2000:]
    assert "LEASE None CURSOR None REDIRECTED False" in r.stdout, r.stdout


def test_the_runner_main_still_isolates_its_test_children():
    import run_tools_tests as rtt
    env = {}
    rtt.isolate_test_env(env)
    assert env["MC2_CURSOR_GUARD_OFF"] == "1" and "mc2-host-lease-test-" in env["MC2_HOST_LEASE_PATH"]
    env = {"MC2_HOST_LEASE_PATH": "x.json"}
    rtt.isolate_test_env(env)
    assert env["MC2_HOST_LEASE_PATH"] == "x.json"   # a caller's own private lease is kept
