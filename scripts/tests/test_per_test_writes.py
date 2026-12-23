"""The root conftest fails a test that writes far more than a test needs to."""
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]


@pytest.mark.skipif(os.name != "nt", reason="Windows counts the bytes of a process")
def test_a_test_that_writes_too_much_fails_and_a_marked_one_may(tmp_path):
    (tmp_path / "test_w.py").write_text("""
import pytest
def write(tmp_path): (tmp_path / "x").write_bytes(bytes(3_000_000))
def test_much(tmp_path): write(tmp_path)
def test_little(tmp_path): (tmp_path / "x").write_bytes(b"x")
@pytest.mark.writes_mb(5)
def test_marked(tmp_path): write(tmp_path)
""")
    (tmp_path / "conftest.py").write_text((ROOT / "conftest.py").read_text(encoding="utf-8"), encoding="utf-8")
    r = subprocess.run([sys.executable, "-B", "-m", "pytest", "test_w.py", "-q", "-rE", "-p", "no:cacheprovider", "--rootdir", str(tmp_path)],
                       env={**os.environ, "MC2_TEST_WRITE_MB": "2"}, capture_output=True, text=True, timeout=50, cwd=tmp_path)  # background-launch: allow pytest child, no engine
    assert r.returncode == 1 and "3 passed, 1 error" in r.stdout, (r.stdout + r.stderr)[-1600:]
    assert "test_much" in r.stdout and "wrote 3 MB, limit 2" in r.stdout
