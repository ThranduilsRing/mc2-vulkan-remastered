"""tools/new_drive_paths.py: a diff may not add a hardcoded A:/ E:/ G:/ path to scripts/ or tools/ Python code (the laptop gate has no E:)."""
import json
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import new_drive_paths as ndp  # noqa: E402
import console_child  # noqa: E402


def _git(repo, *a):
    console_child.run_console(subprocess.run, ["git", "-C", str(repo), "-c", "user.name=t", "-c", "user.email=t@t", *a], check=True, capture_output=True)  # background-launch: allow test fixture git on a tmp repo


def _repo(tmp_path, old, new, rel="scripts/x.py"):
    (tmp_path / "scripts").mkdir()
    p = tmp_path / rel
    _git(tmp_path, "init", "-q", "-b", "main")
    p.write_text(old)
    _git(tmp_path, "add", ".")
    _git(tmp_path, "commit", "-qm", "base")
    _git(tmp_path, "checkout", "-qb", "lane")
    p.write_text(new)
    _git(tmp_path, "commit", "-qam", "lane")


def _check(tmp_path, monkeypatch):
    monkeypatch.chdir(tmp_path)
    return ndp.check("main", "lane")


def test_added_hardcoded_drive_path_is_flagged(tmp_path, monkeypatch):
    _repo(tmp_path, 'OLD = "A:/Games/old"\n', 'OLD = "A:/Games/old"\nCACHE = "A:/mc2-cook-cache"\n')
    bad = _check(tmp_path, monkeypatch)
    assert len(bad) == 1 and "scripts/x.py:2" in bad[0] and "A:/mc2-cook-cache" in bad[0]   # the pre-existing line is not re-flagged


def test_env_default_docstring_comment_marker_and_tests_are_fine(tmp_path, monkeypatch):
    new = ('"""Mentions E:/mc2-archive in prose."""\nimport os\n'
           'R = os.environ.get("MC2_ROOT", "A:/Games/mc2-main")\n'
           '# D:/mc2-tmp in a comment\n'
           'T = "D:/mc2-x"  # drive-path: ok PC-only tool\n')
    _repo(tmp_path, "X = 1\n", new)
    assert _check(tmp_path, monkeypatch) == []
    assert not ndp.checked("scripts/tests/test_a.py") and not ndp.checked("tools/lane_slot.py") and ndp.checked("scripts/merge_gate.py")


def test_pc_write_roots():
    from smoke_lib import paths
    assert paths.INSTALL_ROOT == "D:/mc2-installs"
    assert paths.PROOF_ROOT == "E:/mc2-live/proofs"
    assert paths.CRASH_ROOT == "E:/mc2-live/crashes"
    assert paths.SCRATCH_ROOT == (os.environ.get("MC2_SCRATCH_ROOT") or "D:/mc2-tmp")   # the laptop gate sets it; 12-22 (owner "Just move the folders"): A: was busy with every slot, build and game


def test_a_new_hand_written_scratch_path_is_refused_whatever_marks_it(tmp_path, monkeypatch):
    new = ('"""D:/mc2-tmp in a docstring is fine."""\nimport os\n'
           'A = os.environ.get("X", "D:/mc2-tmp/dispatch")\n'
           'B = "A:/mc2-tmp/x"  # drive-path: ok PC-only tool\n'
           'C = r"d:\\mc2-tmp\\y"\n'
           'D = f"D:/mc2-tmp/{A}"\n'
           'E = "D:/mc2-tmpfs"\n')
    _repo(tmp_path, "X = 1\n", new, rel="scripts/lane_new.py")
    bad = _check(tmp_path, monkeypatch)
    assert [b.split(":")[1] for b in bad if "hand-written scratch path" in b] == ["3", "4", "5", "6"]


def test_scratch_guard_covers_lane_tools_and_job_files_but_not_tests(tmp_path):
    _tree(tmp_path, {
        "tools/lane_x.py": 'L = "D:/mc2-tmp/a"\n',
        "tools/farm/job.json": '{"env": {"TMP": "D:/mc2-tmp"}}\n',
        "scripts/run.cmd": 'set TEMP=A:\\mc2-tmp\r\n',
        "scripts/smoke_lib/paths.py": 'SCRATCH_ROOT = "A:/mc2-tmp"\n',
        "scripts/tests/test_x.py": 'T = "D:/mc2-tmp"\n',
        "tools/known.py": 'K = "D:/mc2-tmp"\n',
        "tools/grew.py": 'K = "D:/mc2-tmp"\nK2 = "D:/mc2-tmp/b"\n',
    })
    bad = ndp.scratch_problems(tmp_path, known={"tools/known.py": 1, "tools/grew.py": 1})
    assert [b.split(":")[0] for b in bad] == ["scripts/run.cmd", "tools/farm/job.json", "tools/grew.py", "tools/lane_x.py"]


def test_guards_read_only_files_git_knows(tmp_path):
    """12-22: run logs in the git-ignored tests/smoke/artifacts of a slot named the scratch folder, and a tip with no fault was handed back."""
    _tree(tmp_path, {
        ".gitignore": "tests/smoke/artifacts/\n",
        "tests/smoke/artifacts/run/job.json": '{"TMP": "D:/mc2-tmp"}\n',
        "tests/smoke/artifacts/run/copy.py": 'P = "E:/mc2-live/x"\n',
        "tools/tracked.py": 'K = "D:/mc2-tmp"\n',
        "tools/new.py": 'K = "D:/mc2-tmp"\n',
    })
    for args in (["init", "-q"], ["add", ".gitignore", "tools/tracked.py"]):
        ndp.console_child.run_console(ndp.subprocess.run, ["git", "-C", str(tmp_path), *args], check=True, capture_output=True)
    assert [b.split(":")[0] for b in ndp.scratch_problems(tmp_path, known={})] == ["tools/new.py", "tools/tracked.py"]
    assert not any(k.startswith("tests/smoke/artifacts") for k in ndp.ratchet_sites(tmp_path))


def test_real_tree_spells_the_scratch_folder_in_one_file():
    assert ndp.scratch_problems(ndp.ROOT) == []


def test_scratch_root_has_its_own_override_and_readers_find_the_old_root(tmp_path, monkeypatch):
    import importlib.util
    new, old = tmp_path / "new", tmp_path / "old"
    monkeypatch.setenv("MC2_SCRATCH_ROOT", str(new))
    monkeypatch.setenv("MC2_WRITE_DRIVE", "Q:")
    spec = importlib.util.spec_from_file_location("paths_under_test", os.path.join(ROOT, "scripts", "smoke_lib", "paths.py"))
    p = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(p)
    assert p.SCRATCH_ROOT == new.as_posix() and p.INSTALL_ROOT == "Q:/mc2-installs"   # installs do not follow scratch, nor the other way round
    monkeypatch.setattr(p, "OLD_SCRATCH_ROOTS", (old.as_posix(),))
    assert p.scratch_roots() == (new.as_posix(),) and p.find_scratch("dispatch/a.log") == f"{new.as_posix()}/dispatch/a.log"
    assert p.onscreen_lock() == f"{new.as_posix()}/onscreen.lock"
    (old / "dispatch").mkdir(parents=True)
    (old / "dispatch" / "a.log").write_text("running")
    assert p.scratch_roots() == (new.as_posix(), old.as_posix()) and p.find_scratch("dispatch/a.log") == f"{old.as_posix()}/dispatch/a.log"
    assert p.onscreen_lock() == f"{old.as_posix()}/onscreen.lock"   # one lock file while old-base lanes still run
    (new / "dispatch").mkdir(parents=True)
    (new / "dispatch" / "a.log").write_text("relaunched")
    os.utime(old / "dispatch" / "a.log", (1, 1))
    assert p.find_scratch("dispatch/a.log") == f"{new.as_posix()}/dispatch/a.log"


def test_a_lane_on_the_root_before_and_a_new_one_find_each_other(tmp_path, monkeypatch):
    """12-22, A: -> D:. paths.py itself with its two folders below tmp_path: as a new lane reads it, and as one that still has its scratch on A:."""
    a, d = tmp_path / "a", tmp_path / "d"
    src = Path(ROOT, "scripts", "smoke_lib", "paths.py").read_text(encoding="utf-8")
    src = re.sub("([AD]):/mc2-tmp", lambda m: {"A": a, "D": d}[m[1]].as_posix(), src)   # one pass: tmp_path itself is below a scratch root
    new, before = {"__name__": "new"}, {"__name__": "before"}
    monkeypatch.delenv("MC2_SCRATCH_ROOT", raising=False)
    exec(compile(src, "paths.py", "exec"), new)
    monkeypatch.setenv("MC2_SCRATCH_ROOT", str(a))
    exec(compile(src, "paths.py", "exec"), before)
    for root in (a, d):
        (root / "dispatch").mkdir(parents=True)
    assert new["scratch_roots"]() == (d.as_posix(), a.as_posix()) and before["scratch_roots"]() == (a.as_posix(), d.as_posix())
    (a / "dispatch" / "x.log").write_text("running")
    assert new["find_scratch"]("dispatch/x.log") == before["find_scratch"]("dispatch/x.log") == f"{a.as_posix()}/dispatch/x.log"
    (d / "dispatch" / "x.log").write_text("launched again")
    os.utime(a / "dispatch" / "x.log", (1, 1))
    assert new["find_scratch"]("dispatch/x.log") == before["find_scratch"]("dispatch/x.log") == f"{d.as_posix()}/dispatch/x.log"
    assert new["onscreen_lock"]() == before["onscreen_lock"]() == f"{d.as_posix()}/onscreen.lock"   # the file the bases of 12-16 to 12-22 lock


def test_lane_temp_goes_to_the_scratch_root(tmp_path, monkeypatch):
    from smoke_lib import paths
    monkeypatch.setattr(paths, "SCRATCH_ROOT", tmp_path.as_posix())
    monkeypatch.setattr(console_child.os, "name", "nt")
    old = paths.OLD_SCRATCH_ROOTS[0]
    env = console_child.scratch_env({"TEMP": "C:\\Users\\x\\Temp", "TMP": old, "TMPDIR": old.replace("/", "\\") + "\\slot03"})
    assert Path(env["TEMP"]) == tmp_path and Path(env["TMP"]) == tmp_path      # C: and the old root itself are moved
    assert env["TMPDIR"].endswith("slot03")                                    # a private folder a caller chose stays


def _tree(root, files):
    for rel, src in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(src, encoding="utf-8")


def test_ratchet_counts_every_drive_letter_including_test_files(tmp_path):
    _tree(tmp_path, {
        "scripts/a.py": '"""E:/docstring"""\nX = "C:/Windows"\nY = r"D:\\x"\n'
                        'import os\nE = os.environ.get("R", "A:/env-default")\nM = "D:/mc2-tmp"  # drive-path: ok PC-only\n',
        "tools/b.py": 'Z = "e:/lower-case"\n',
        "tests/smoke/harness.py": 'T = "A:/Games/x"\n',
        "tests/t/test_c.py": 'T = "A:/Games/x"\n',
        "tools/lane_x.py": 'L = "A:/Games/x"\n',
        "tools/node_modules/d.py": 'N = "E:/x"\n',
        "docs/e.md": 'N = "E:/x"\n',
    })
    assert ndp.ratchet_sites(tmp_path) == {"scripts/a.py": [2, 3], "tests/smoke/harness.py": [1]}


def test_ratchet_fails_on_a_new_site_and_on_an_unknown_file(tmp_path):
    baseline = tmp_path / "baseline.json"
    _tree(tmp_path, {"scripts/a.py": 'X = "A:/x"\n'})
    assert ndp.check_ratchet(tmp_path, baseline) == ["scripts/a.py: 1 hardcoded drive path(s), baseline allows 0 (lines 1)"]
    assert ndp.write_baseline(tmp_path, baseline) == 1
    assert ndp.check_ratchet(tmp_path, baseline) == []
    _tree(tmp_path, {"scripts/a.py": 'X = "A:/x"\nX2 = "A:/y"\n', "scripts/new.py": 'N = "D:/mc2-tmp"\n'})
    bad = ndp.check_ratchet(tmp_path, baseline)
    assert [b.split(":")[0] for b in bad] == ["scripts/a.py", "scripts/new.py"]
    _tree(tmp_path, {"scripts/a.py": 'X = 1\n', "scripts/new.py": 'N = 1\n'})   # a drop never fails
    assert ndp.check_ratchet(tmp_path, baseline) == []
    assert ndp.write_baseline(tmp_path, baseline) == 0 and json.loads(baseline.read_text(encoding="utf-8")) == {}


def test_real_tree_is_within_the_ratchet_baseline():
    assert ndp.check_ratchet(ndp.ROOT) == []
    assert "scripts/paths.py" not in json.loads(ndp.BASELINE.read_text(encoding="utf-8"))   # its defaults are marked
