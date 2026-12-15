"""pc_run row reuse: same tree reuses PASS rows by default; FAIL, changed tree and --fresh rerun."""
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import console_child  # noqa: E402
import pc_run  # noqa: E402

N = 5
ROWS = [f"r{i}" for i in range(1, N + 1)]
PROG = ("import sys, pathlib\n"
        "name, runs, gate = sys.argv[1:4]\n"
        "open(runs, 'a').write(name + ' ')\n"
        "sys.exit(0 if name != 'r3' or pathlib.Path(gate).exists() else 1)\n")


def git(repo, *a):
    console_child.run_console(subprocess.run, ["git", "-C", str(repo), *a], check=True, capture_output=True)


def setup(tmp_path, monkeypatch):
    repo = tmp_path / "wt"
    repo.mkdir()
    git(repo, "init", "-q")
    git(repo, "config", "user.email", "t@t")
    git(repo, "config", "user.name", "t")
    (repo / "f.txt").write_text("1")
    git(repo, "add", "f.txt")
    git(repo, "commit", "-qm", "c1")
    runs, gate, prog = tmp_path / "runs.txt", tmp_path / "row3_ok", tmp_path / "prog.py"
    prog.write_text(PROG)

    def fake_plan(row, ctx):
        return pc_run.Step(row=row, name=pc_run.row_name(row), needs_build=False, cmds=[[sys.executable, str(prog), row, str(runs), str(gate)]])

    monkeypatch.setattr(pc_run, "plan", fake_plan)
    monkeypatch.setattr(pc_run, "PROOFS", tmp_path / "proofs")
    monkeypatch.setattr(pc_run, "INSTALL_ROOT", tmp_path / "inst")
    monkeypatch.setattr(pc_run, "merge_jobs", lambda: 1)
    return repo, runs, gate


def executed(runs):
    out = runs.read_text().split() if runs.exists() else []
    runs.unlink(missing_ok=True)
    return out


def test_only_failed_row_reruns(tmp_path, monkeypatch, capsys):
    repo, runs, gate = setup(tmp_path, monkeypatch)
    assert pc_run.run_rows(ROWS, repo) == 1
    assert executed(runs) == ROWS
    assert pc_run.run_rows(ROWS, repo) == 1      # r3 still fails: a FAIL is never reused, the four PASSes are
    assert executed(runs) == ["r3"]
    gate.write_text("ok")
    capsys.readouterr()
    assert pc_run.run_rows(ROWS, repo) == 0
    assert executed(runs) == ["r3"]
    out = capsys.readouterr().out
    assert out.count("reused PASS receipt") == 4 and "reused 4/5 rows" in out
    assert pc_run.run_rows(ROWS, repo) == 0      # all five now reused
    assert executed(runs) == []


def test_fresh_and_changed_tree_rerun_all(tmp_path, monkeypatch):
    repo, runs, gate = setup(tmp_path, monkeypatch)
    gate.write_text("ok")
    assert pc_run.run_rows(ROWS, repo) == 0
    executed(runs)
    assert pc_run.run_rows(ROWS, repo, fresh=True) == 0
    assert executed(runs) == ROWS
    (repo / "f.txt").write_text("2")             # uncommitted change: new tree key
    assert pc_run.run_rows(ROWS, repo) == 0
    assert executed(runs) == ROWS
    git(repo, "commit", "-qam", "c2")            # committed: another tree again
    assert pc_run.run_rows(ROWS, repo) == 0
    assert executed(runs) == ROWS
    assert pc_run.run_rows(ROWS, repo) == 0      # same tree again: reused
    assert executed(runs) == []


def test_tree_key_folds_untracked_files_but_not_ignored_ones(tmp_path, monkeypatch):
    repo, runs, gate = setup(tmp_path, monkeypatch)
    assert pc_run.tree_key(repo) == pc_run.git(repo, "rev-parse", "HEAD^{tree}")   # a clean tree keeps the old key format
    (repo / ".gitignore").write_text("ign.txt\n")
    git(repo, "add", ".gitignore")
    git(repo, "commit", "-qm", "ignore")
    clean = pc_run.tree_key(repo)
    (repo / "ign.txt").write_text("x")
    assert pc_run.tree_key(repo) == clean                          # ignored: not an input
    (repo / "new_test.py").write_text("a")
    k1 = pc_run.tree_key(repo)
    assert k1 != clean and "-dirty" in k1
    (repo / "new_test.py").write_text("b")
    assert pc_run.tree_key(repo) != k1                             # content change of an untracked file changes the key
