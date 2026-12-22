"""merge-1217-025038 (and -011201): the dispatcher-launched gate inherits a PATH where System32/WindowsApps come before Git, so
shutil.which("bash") in a test was the WSL launcher: test_box_run_robust's lease-gate shells read back '\\x00' (UTF-16 'no distro')
and every merge_run contracts row went red on main. scripts/tests/conftest.py puts Git's bash first for the whole test session."""
import os
import shutil
import sys

import pytest


@pytest.mark.skipif(sys.platform != "win32", reason="Windows PATH order only")
def test_bash_on_the_test_path_is_git_bash_not_the_wsl_launcher():
    found = (shutil.which("bash") or "").lower()
    assert found and "system32" not in found and "windowsapps" not in found, (found, os.environ.get("PATH", "")[:300])
