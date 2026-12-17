"""contracts_cache.affected_rows: a declared per-merge row also runs when its own code (the files its command names and the local
python they import) changes, so the gate tooling can leave pc_run's full-board floor without a row missing its own code."""
import os
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import console_child  # noqa: E402
import contracts_cache as cc  # noqa: E402

FILES = {
    "scripts/check-contracts.sh": 'run_check "row_a"   "py -3 scripts/check-a.py --quiet"\n'
                                  'run_check_tri "row_b" "py -3 -B -m pytest scripts/tests/test_b.py -q"\n'
                                  'run_nightly "row_n" "py -3 scripts/check-n.py"\n',
    "scripts/contracts-cache-inputs.txt": "row_a: data/a\nrow_b: data/b\nrow_n: data/n\n",
    "scripts/check-a.py": "import helper_a\n",
    "scripts/helper_a.py": "import os\n",
    "scripts/tests/test_b.py": "import helper_b\n",
    "scripts/helper_b.py": "",
    "scripts/check-n.py": "import helper_a\n",
    "tools/ops/dispatch.py": "import os\n",
}


def _repo(tmp_path):
    for rel, text in FILES.items():
        (tmp_path / rel).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / rel).write_text(text, encoding="utf-8")
    console_child.run_console(subprocess.run, ["git", "init", "-q"], cwd=tmp_path, check=True, capture_output=True)
    console_child.run_console(subprocess.run, ["git", "add", "-A"], cwd=tmp_path, check=True, capture_output=True)
    return str(tmp_path)


def test_a_rows_own_code_triggers_it(tmp_path, monkeypatch):
    monkeypatch.setattr(cc, "tip_passed", lambda repo, label: False)
    repo = _repo(tmp_path)
    assert cc.affected_rows(repo, ["data/a/x.bin"]) == {"row_a"}                 # the table
    assert cc.affected_rows(repo, ["scripts/check-a.py"]) == {"row_a"}           # the entry script
    assert cc.affected_rows(repo, ["scripts/helper_a.py"]) == {"row_a"}          # its import (row_n is nightly: no code trigger)
    assert cc.affected_rows(repo, ["scripts/helper_b.py"]) == {"row_b"}          # a pytest row's module imports
    assert cc.affected_rows(repo, ["tools/ops/dispatch.py"]) == set()            # tooling no row runs triggers nothing
    assert cc.affected_rows(repo, []) == set()


def test_board_commands_reads_per_merge_rows_only(tmp_path):
    repo = _repo(tmp_path)
    assert cc.board_commands(repo) == {"row_a": "py -3 scripts/check-a.py --quiet",
                                       "row_b": "py -3 -B -m pytest scripts/tests/test_b.py -q"}


def test_real_board_dispatch_change_runs_no_cxx_row():
    from pathlib import Path
    root = str(Path(__file__).resolve().parents[2])
    rows = cc.affected_rows(root, ["tools/ops/dispatch.py", "scripts/tests/test_dispatch.py"])
    assert not rows & {"vk_shaders_compile", "vulkan_bindings", "render_no_update", "log_tag_census", "sim_include_firewall"}, rows
