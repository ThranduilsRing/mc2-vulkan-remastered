"""F-FLOOR-1217: a test process removes the private MC2_* scratch named for its own pid, and nothing else."""
import importlib.util
import os
from pathlib import Path

_spec = importlib.util.spec_from_file_location("root_conftest_mod", Path(__file__).resolve().parents[2] / "conftest.py")


def _load():
    m = importlib.util.module_from_spec(_spec)
    _spec.loader.exec_module(m)
    return m


def test_own_scratch_only(tmp_path):
    c = _load()
    mine_dir, mine_lease = tmp_path / "mc2-build-tokens-test-77", tmp_path / "mc2-host-lease-test-77.json"
    other = tmp_path / "mc2-build-tokens-test-78"
    outside = tmp_path / "sub" / "mc2-precheck-receipts-test-77"
    for d in (mine_dir, other, outside):
        d.mkdir(parents=True)
        (d / "f").write_text("x")
    mine_lease.write_text("{}")
    Path(str(mine_lease) + ".queue.lock").write_text("")
    env = {"MC2_BUILD_TOKEN_DIR": str(mine_dir), "MC2_HOST_LEASE_PATH": str(mine_lease), "MC2_PRECHECK_RECEIPTS": str(outside),
           "MC2_BOX_PROOFS": str(other), "PATH": str(tmp_path)}
    paths = c.own_test_scratch(env, pid=77, tmp=str(tmp_path))
    c.remove_own_test_scratch(paths)
    assert not mine_dir.exists() and not mine_lease.exists() and not Path(str(mine_lease) + ".queue.lock").exists()
    assert other.exists() and outside.exists()   # another pid's dir and a path not directly under temp are never touched
