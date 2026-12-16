"""intentional_changes() reads the manifest per commit layout: scripts/ path first, legacy root path second."""
import hashlib
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT))
import asset_parity as ap  # noqa: E402
import console_child  # noqa: E402

NEW = "scripts/intentional-asset-changes.json"
OLD = "intentional-asset-changes.json"
H1 = hashlib.sha256(b"one").hexdigest()
H2 = hashlib.sha256(b"two").hexdigest()


def _git(root, *args):
    return console_child.run_console(subprocess.run, ["git", "-C", str(root), *args],
                                     capture_output=True, text=True, check=True).stdout.strip()


def _commit(tmp_path, files):
    root = tmp_path / "repo"
    root.mkdir()
    _git(root, "init", "-q")
    _git(root, "config", "user.email", "t@example.invalid")
    _git(root, "config", "user.name", "T")
    for rel, text in files.items():
        (root / rel).parent.mkdir(parents=True, exist_ok=True)
        (root / rel).write_text(text, encoding="utf-8")
        _git(root, "add", rel)
    _git(root, "commit", "-q", "--allow-empty", "-m", "c")
    return root, _git(root, "rev-parse", "HEAD")


def test_new_path_is_read(tmp_path):
    root, c = _commit(tmp_path, {NEW: '{"data/a.png": "%s"}' % H1})
    assert ap.intentional_changes(c, root) == {"data/a.png": H1}


def test_old_path_still_read_for_historical_commits(tmp_path):
    root, c = _commit(tmp_path, {OLD: '{"data/b.png": "%s"}' % H2})
    assert ap.intentional_changes(c, root) == {"data/b.png": H2}


def test_new_wins_when_both_present(tmp_path):
    root, c = _commit(tmp_path, {NEW: '{"data/a.png": "%s"}' % H1, OLD: '{"data/b.png": "%s"}' % H2})
    assert ap.intentional_changes(c, root) == {"data/a.png": H1}


def test_neither_is_empty(tmp_path):
    root, c = _commit(tmp_path, {"x.txt": "x"})
    assert ap.intentional_changes(c, root) == {}


def test_malformed_new_does_not_fall_back_to_old(tmp_path):
    root, c = _commit(tmp_path, {NEW: "{not json", OLD: '{"data/b.png": "%s"}' % H2})
    with pytest.raises(ValueError):
        ap.intentional_changes(c, root)


def test_hash_mismatch_still_rejected(tmp_path):
    root, c = _commit(tmp_path, {NEW: '{"data/a.png": "short"}'})
    with pytest.raises(ValueError, match="invalid path/hash"):
        ap.intentional_changes(c, root)


@pytest.mark.parametrize("layout,expect", [({OLD: '{"data/b.png": "%s"}' % H2}, {"data/b.png": H2}),
                                           ({NEW: '{"data/a.png": "%s"}' % H1}, {"data/a.png": H1}),
                                           ({NEW: '{"data/a.png": "%s"}' % H1, OLD: '{"data/b.png": "%s"}' % H2},
                                            {"data/a.png": H1})])
def test_inventory_reads_by_commit_layout(tmp_path, layout, expect):
    from tools.playtest import generate_inventory as gen
    root, c = _commit(tmp_path, layout)
    assert gen.read_intentional(c, root) == expect


def test_inventory_missing_manifest_fails(tmp_path):
    from tools.playtest import generate_inventory as gen
    root, c = _commit(tmp_path, {"x.txt": "x"})
    with pytest.raises(Exception):
        gen.read_intentional(c, root)


def test_inventory_malformed_new_fails(tmp_path):
    from tools.playtest import generate_inventory as gen
    root, c = _commit(tmp_path, {NEW: "{bad", OLD: '{"data/b.png": "%s"}' % H2})
    with pytest.raises(ValueError):
        gen.read_intentional(c, root)
