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
names[9] = "ends with a space "
opt = dict(a[2:].split("=", 1) for a in sys.argv[1:] if "=" in a)
if "--list-test-cases" in sys.argv:
    print("[doctest] listing all test case names\\n=====")
    print("\\n".join(names) + "\\n=====\\n[doctest] unskipped test cases passing the current filters: 100")
    sys.exit(0)
record, fault, here = open(opt["cases-ran"], "w", encoding="utf-8", newline="\\n"), os.environ.get("FAULT", ""), opt["first"] == "50"
for i in range(int(opt.get("first", 1)), int(opt.get("last", 10 ** 9)) + 1):
    if i > 100:
        break
    if here and fault == "exit":
        sys.exit(0)
    print("ran", i, os.environ["TEMP"] + "|" + os.getcwd())
    if not (here and fault == "skip"):
        record.write(names[i - 1] + "\\n")
    if i == int(os.environ.get("RED", 0)):
        print("=====\\nx.cpp(1):\\nTEST CASE:  " + names[i - 1] + "\\n\\nx.cpp(2): ERROR: CHECK( x )\\n=====")
        sys.exit(1)
record.write("end 0\\n")
if not (here and fault == "no summary"):
    print("[doctest] Status: SUCCESS!")
"""


@pytest.fixture
def command(tmp_path):
    (tmp_path / "fake.py").write_text(FAKE, encoding="utf-8")
    return [sys.executable, "-B", str(tmp_path / "fake.py")]


def ran(out):
    lines = [line.split(" ", 2) for line in out.splitlines() if line.startswith("ran ")]
    return [int(n) for _, n, _ in lines], [temp for *_, temp in lines]


def test_every_case_runs_once_in_order_and_each_range_has_its_own_temp(command, capsys, tmp_path):
    env = dict(os.environ)
    names = bch.unit_cases(command, env)
    parts = bch.unit_parts(names)
    assert (50, 50) in parts and parts[0][0] == 1 and parts[-1][1] is None       # the sweep alone; open at the end
    assert bch.run_unit_parts(command, env, names, tmp_path) == 0
    out = capsys.readouterr().out
    assert f"100 of 100 listed cases ran, in {len(parts)} ranges" in out
    cases, temps = ran(out)
    assert cases == list(range(1, 101))
    for folders in zip(*(t.split("|") for t in temps)):      # the temp folders, the working folders
        assert len(set(folders)) == len(parts) and not any(os.path.exists(f) for f in folders)
    assert all(tmp_path in Path(t.split("|")[1]).parents for t in temps)


@pytest.mark.parametrize("red", [1, 50, 100])
def test_one_red_case_makes_the_run_red_and_is_named(command, capsys, red, tmp_path):
    env = dict(os.environ, RED=str(red))
    assert bch.run_unit_parts(command, env, bch.unit_cases(command, env), tmp_path) == 1
    out = capsys.readouterr().out.split("---- failing doctest cases")[1]
    assert "x.cpp(1):  TEST CASE:  " + ("surf/sweep: slow" if red == 50 else f"group/case {red}") in out


@pytest.mark.parametrize("fault,said", [
    ("exit", "0 cases ran, 1 are listed; 'surf/sweep: slow' did not run"),       # left early with code 0
    ("skip", "0 cases ran, 1 are listed; 'surf/sweep: slow' did not run"),       # reached its end without the case
    ("no summary", "the log does not end with the summary of the test program"),
])
def test_exit_code_0_without_every_case_and_the_summary_is_red(command, capsys, fault, said, tmp_path):
    env = dict(os.environ, FAULT=fault)
    assert bch.run_unit_parts(command, env, bch.unit_cases(command, env), tmp_path) == 1
    out = capsys.readouterr().out
    assert f"cases 50..50: INCOMPLETE: {said}" in out and ("100 of 100" in out) == (fault == "no summary") and " 1 red" in out


@pytest.mark.parametrize("damage,said", [
    (lambda log: log.unlink(), "no log"),
    (lambda log: log.write_text(""), "the log does not end with the summary of the test program"),
    (lambda log: log.write_text(log.read_text()[:-9]), "the log does not end with the summary of the test program"),
])
def test_a_missing_empty_or_cut_log_is_red_though_every_case_ran(command, capsys, monkeypatch, damage, said, tmp_path):
    real = bch.run_with_tree_timeout

    def run(argv, *a, log_path, **k):
        rc = real(argv, *a, log_path=log_path, **k)
        if "--first=50" in argv:
            damage(log_path)
        return rc
    monkeypatch.setattr(bch, "run_with_tree_timeout", run)
    env = dict(os.environ)
    assert bch.run_unit_parts(command, env, bch.unit_cases(command, env), tmp_path) == 1
    assert f"cases 50..50: INCOMPLETE: {said}" in capsys.readouterr().out


def test_a_range_that_was_killed_for_its_time_is_a_timeout_even_beside_a_red_one(capsys, monkeypatch, tmp_path):
    codes = {1: 0, 50: None, 51: 1}
    monkeypatch.setattr(bch, "unit_parts", lambda names: [(1, 49), (50, 50), (51, None)])
    monkeypatch.setattr(bch, "run_with_tree_timeout", lambda command, *a, **k: codes[int(command[2].partition("=")[2])])
    assert bch.run_unit_parts(["x"], {}, [str(n) for n in range(100)], tmp_path) is None
    assert "cases 50..50: TIMED OUT" in capsys.readouterr().out


def test_an_unreadable_list_runs_the_program_whole(tmp_path):
    (tmp_path / "old.py").write_text("print('no list here')", encoding="utf-8")
    assert bch.unit_cases([sys.executable, str(tmp_path / "old.py")], dict(os.environ)) == []
