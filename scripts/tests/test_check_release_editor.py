"""The release cut refuses a Mission Editor that was not built at mc2.exe's commit (scripts/check_release_editor.py)."""
import pathlib
import sys

REPO = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
import check_release_editor as cre  # noqa: E402


def exe(path, sha=None, dirty=0, launcher=True):
    body = b"MZ\0\0pad\0" + (b"MC2EDITORLAUNCHER1\0" if launcher else b"")
    if sha:
        body += ("MC2FP1|%s|%d|claude/x|2026-12-06T12:00:00|G:/wt|FP1END" % (sha, dirty)).encode() + b"\0"
    path.write_bytes(body + b"\0" * 64)


def stage(tmp, game="a" * 12, editor="a" * 12, editor_dirty=0, with_editor=True, launcher=True):
    exe(tmp / "mc2.exe", game, launcher=False)
    if with_editor:
        exe(tmp / "Mission Editor.exe", editor, editor_dirty, launcher)
    return tmp


def test_same_commit_passes(tmp_path):
    assert cre.problems(stage(tmp_path)) == []


def test_stale_editor_commit_is_refused(tmp_path):
    bad = cre.problems(stage(tmp_path, editor="b" * 12))
    assert len(bad) == 1 and "rebuild the launcher" in bad[0]


def test_missing_editor_and_unstamped_editor_are_refused(tmp_path):
    assert "missing" in cre.problems(stage(tmp_path, with_editor=False))[0]
    exe(tmp_path / "Mission Editor.exe", None)   # an old binary with no fingerprint at all
    assert "no build fingerprint" in cre.problems(tmp_path)[0]


def test_legacy_standalone_editor_is_refused_even_at_the_same_commit(tmp_path):
    bad = cre.problems(stage(tmp_path, launcher=False))
    assert len(bad) == 1 and "not the editor launcher" in bad[0]


def test_dirty_editor_is_refused(tmp_path):
    assert any("dirty" in p for p in cre.problems(stage(tmp_path, editor_dirty=1)))


def test_release_script_always_builds_and_checks_the_editor():
    s = (REPO / "scripts" / "build_release.sh").read_text()
    assert s.index("ninja_build.py mc2_editor_launcher EditRel") < s.index('check_release_editor.py" "$DEPLOY"')
    assert "MC2_RELEASE_STALE_EDITOR_OK" not in s
