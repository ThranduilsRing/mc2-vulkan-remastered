"""build_contract_harnesses: the full unit run is cut into ranges that together run every case once, and one red range makes the run red."""
import os
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import build_contract_harnesses as bch  # noqa: E402

FAKE = """import os, sys
names = [f"group/case {i}" for i in range(1, 101)]
names[49] = "surf/sweep: slow"
opt = dict(a[2:].split("=", 1) for a in sys.argv[1:] if "=" in a)
if "--list-test-cases" in sys.argv:
    print("[doctest] listing all test case names\\n=====")
    print("\\n".join(names) + "\\n=====\\n[doctest] unskipped test cases passing the current filters: 100")
    sys.exit(0)
for i in range(int(opt.get("first", 1)), int(opt.get("last", 10 ** 9)) + 1):
    if i > 100:
        break
    print("ran", i, os.environ["TEMP"])
    if i == int(os.environ.get("RED", 0)):
        print("=====\\nx.cpp(1):\\nTEST CASE:  " + names[i - 1] + "\\n\\nx.cpp(2): ERROR: CHECK( x )\\n=====")
        sys.exit(1)
"""


@pytest.fixture
def command(tmp_path):
    (tmp_path / "fake.py").write_text(FAKE, encoding="utf-8")
    return [sys.executable, "-B", str(tmp_path / "fake.py")]


def ran(out):
    lines = [line.split(" ", 2) for line in out.splitlines() if line.startswith("ran ")]
    return [int(n) for _, n, _ in lines], [temp for *_, temp in lines]


def test_every_case_runs_once_in_order_and_each_range_has_its_own_temp(command, capsys):
    env = dict(os.environ)
    parts = bch.unit_parts(command, env)
    assert (50, 50) in parts and parts[0][0] == 1 and parts[-1][1] is None       # the sweep alone; open at the end
    assert bch.run_unit_parts(command, env, parts) == 0
    cases, temps = ran(capsys.readouterr().out)
    assert cases == list(range(1, 101))
    assert len(set(temps)) == len(parts) and not any(os.path.exists(t) for t in temps)


@pytest.mark.parametrize("red", [1, 50, 100])
def test_one_red_case_makes_the_run_red_and_is_named(command, capsys, red):
    env = dict(os.environ, RED=str(red))
    assert bch.run_unit_parts(command, env, bch.unit_parts(command, env)) == 1
    out = capsys.readouterr().out.split("---- failing doctest cases")[1]
    assert "x.cpp(1):  TEST CASE:  " + ("surf/sweep: slow" if red == 50 else f"group/case {red}") in out


def test_a_range_that_was_killed_for_its_time_is_a_timeout_even_beside_a_red_one(capsys, monkeypatch):
    codes = {1: 0, 50: None, 51: 1}
    monkeypatch.setattr(bch, "run_with_tree_timeout", lambda command, *a, **k: codes[int(command[1].partition("=")[2])])
    assert bch.run_unit_parts(["x"], {}, [(1, 49), (50, 50), (51, None)]) is None
    assert "cases 50..50: TIMED OUT" in capsys.readouterr().out


def test_an_unreadable_list_runs_the_program_whole(tmp_path):
    (tmp_path / "old.py").write_text("print('no list here')", encoding="utf-8")
    assert bch.unit_parts([sys.executable, str(tmp_path / "old.py")], dict(os.environ)) == []
