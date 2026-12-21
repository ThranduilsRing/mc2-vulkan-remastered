"""tools/new_drive_paths.py: a diff may not add a hardcoded A:/ E:/ G:/ path to scripts/ or tools/ Python code (the laptop gate has no E:)."""
import json
import os
import subprocess
import sys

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
           'T = "D:/mc2-tmp"  # drive-path: ok PC-only tool\n')
    _repo(tmp_path, "X = 1\n", new)
    assert _check(tmp_path, monkeypatch) == []
    assert not ndp.checked("scripts/tests/test_a.py") and not ndp.checked("tools/lane_slot.py") and ndp.checked("scripts/merge_gate.py")


def test_pc_write_roots_use_g():
    from smoke_lib import paths
    assert paths.INSTALL_ROOT == "D:/mc2-installs"
    assert paths.PROOF_ROOT == "E:/mc2-live/proofs"
    assert paths.CRASH_ROOT == "E:/mc2-live/crashes"
    assert paths.SCRATCH_ROOT == "D:/mc2-tmp"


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
