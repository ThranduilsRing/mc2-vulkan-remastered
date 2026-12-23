"""Board share: inside the parallel contracts board a pytest row (scripts_tests / tools_tests) grows into the slots the other rows
leave idle, never past the board's -j in total. Regression for sentinel merge-1217-115639: scripts_tests ran its 293 modules one at a
time (MC2_TEST_JOBS=1 for every board row) for 1130 s while the board's other slots sat idle."""
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import console_child  # noqa: E402
import run_tools_tests as rtt  # noqa: E402


def _slot(board, i, label, done=False):
    (board / f"{i}.run").write_text(label, encoding="utf-8")
    if done:
        (board / f"{i}.rc").write_text("0", encoding="utf-8")


def test_share_outside_the_board_is_the_floor(tmp_path):
    assert rtt.board_share(1, board_dir="", board_jobs=6) == 1
    assert rtt.board_share(3, board_dir=str(tmp_path / "missing"), board_jobs=6) == 3
    assert rtt.board_share(2, board_dir=str(tmp_path), board_jobs="x") == 2


def test_share_takes_only_the_idle_slots_split_between_pytest_rows(tmp_path):
    _slot(tmp_path, 0, "scripts_tests")
    _slot(tmp_path, 1, "tools_tests")
    for i, label in enumerate(("audio_music_stream", "boundaries", "lint_x", "dup_check"), start=2):
        _slot(tmp_path, i, label)
    assert rtt.board_share(1, board_dir=str(tmp_path), board_jobs=6) == 1      # board full: one module each
    for i in (2, 3, 4, 5):
        (tmp_path / f"{i}.rc").write_text("0", encoding="utf-8")
    assert rtt.board_share(1, board_dir=str(tmp_path), board_jobs=6) == 3      # the other rows are done: 6 split two ways
    (tmp_path / "1.rc").write_text("0", encoding="utf-8")
    assert rtt.board_share(1, board_dir=str(tmp_path), board_jobs=6) == 6      # the last long pole gets the whole board


def test_share_reserves_the_active_shader_workers(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_SHADER_JOBS", "3")
    _slot(tmp_path, 0, "scripts_tests")
    _slot(tmp_path, 1, "tools_tests")
    _slot(tmp_path, 2, "vk_shaders_compile")
    assert rtt.board_share(1, board_dir=str(tmp_path), board_jobs=6) == 1
    _slot(tmp_path, 2, "vk_shaders_compile", done=True)
    assert rtt.board_share(1, board_dir=str(tmp_path), board_jobs=6) == 3


def _run_all_width(monkeypatch, tmp_path, board_jobs, others_running):
    board = tmp_path / "board"
    board.mkdir()
    _slot(board, 0, "scripts_tests")
    for i in range(others_running):
        _slot(board, 1 + i, f"row{i}")
    monkeypatch.setenv("MC2_BOARD_DIR", str(board))
    monkeypatch.setenv("MC2_BOARD_JOBS", str(board_jobs))
    monkeypatch.setenv("MC2_TEST_CACHE_DIR", str(tmp_path / "cache"))
    monkeypatch.setattr(rtt, "recorded_runs", lambda cache, tier: {})
    monkeypatch.setattr(rtt, "xdist_available", lambda: False)
    lock, live, widest, seen_env = threading.Lock(), [0], [0], []

    def fake_run_module(mod, env=None, workers=0):
        seen_env.append(env or {})
        with lock:
            live[0] += 1
            widest[0] = max(widest[0], live[0])
        time.sleep(0.3)
        with lock:
            live[0] -= 1
        return mod, 0, [], ""

    monkeypatch.setattr(rtt, "run_module", fake_run_module)
    mods = [f"scripts/tests/test_fake_{n}.py" for n in range(12)]
    results = rtt.run_all(mods, 1, "board-share-test", no_cache=True)
    assert [r[0] for r in results] == mods and all(r[1] == 0 for r in results)
    assert not any("MC2_BOARD_DIR" in e or "MC2_BOARD_JOBS" in e for e in seen_env)  # module children never see the slot map
    return widest[0]


@pytest.mark.timeout(60)
def test_run_all_grows_into_idle_board_slots(monkeypatch, tmp_path):
    assert _run_all_width(monkeypatch, tmp_path, board_jobs=4, others_running=0) == 4


@pytest.mark.timeout(60)
def test_run_all_never_exceeds_the_board(monkeypatch, tmp_path):
    assert _run_all_width(monkeypatch, tmp_path, board_jobs=4, others_running=2) == 2


@pytest.mark.timeout(120)
def test_board_names_its_slot_map_to_the_pytest_rows_and_hands_on_the_time_of_each_module(tmp_path):
    script = Path(ROOT, "scripts/check-contracts.sh").read_text(encoding="utf-8")
    probe = (r'run_check "scripts_tests" "test \"$MC2_TEST_JOBS\" -eq 1 && test \"\$MC2_BOARD_JOBS\" -eq 6 && grep -qx scripts_tests \"\$MC2_BOARD_DIR\"/*.run'
             ' && echo [run_tests] module scripts/tests/test_x.py rc=0 secs=71 workers=4"')
    script, n = re.subn(r'^run_check "scripts_tests".*$', lambda _: probe, script, flags=re.M)
    assert n == 1
    fixture = tmp_path / "board.sh"
    fixture.write_text(script, encoding="utf-8", newline="\n")
    sys.path.insert(0, ROOT)
    from tools import lane_merge as lm
    result = subprocess.run([lm.git_bash(), fixture.as_posix(), "--rows", "^scripts_tests$", "--no-cache", "-j6"],
                            cwd=ROOT, env=dict(os.environ, MC2_TEST_JOBS="18"), capture_output=True, text=True,
                            **console_child.child_kwargs(redirected=True))
    assert result.returncode == 0, result.stdout + result.stderr
    assert "scripts_tests" in result.stdout
    rows = [line for line in result.stdout.splitlines() if line.startswith("[contracts] row ")]
    assert [r.partition(" secs=")[0] for r in rows[:2]] == ["[contracts] row start: scripts_tests", "[contracts] row done: scripts_tests rc=0"]
    assert rows[2:] == ["[contracts] row start: scripts_tests:scripts/tests/test_x.py",
                        "[contracts] row done: scripts_tests:scripts/tests/test_x.py rc=0 secs=71"]
