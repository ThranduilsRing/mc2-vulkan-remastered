"""The release cut refuses a Mission Editor that was not built at mc2.exe's commit (scripts/check_release_editor.py)."""
import pathlib
import sys

REPO = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
import check_release_editor as cre  # noqa: E402
import pytest  # noqa: E402

UNCACHED = "MC2_COMPILE_CACHE:BOOL=OFF\nCMAKE_BUILD_TYPE:STRING=RelWithDebInfo\nCMAKE_CXX_COMPILER_LAUNCHER:STRING=\n"


def exe(path, sha=None, dirty=0, launcher=True):
    body = b"MZ\0\0pad\0" + (b"MC2EDITORLAUNCHER1\0" if launcher else b"")
    if sha:
        body += ("MC2FP1|%s|%d|claude/x|2026-12-06T12:00:00|G:/wt|FP1END" % (sha, dirty)).encode() + b"\0"
    path.write_bytes(body + b"\0" * 64)


def stage(tmp, game="a" * 12, editor="a" * 12, editor_dirty=0, with_editor=True, launcher=True):
    exe(tmp / "mc2.exe", game, launcher=False)
    if with_editor:
        exe(tmp / "Mission Editor.exe", editor, editor_dirty, launcher)
    release_tree(tmp)
    return tmp


def release_tree(tmp, config=UNCACHED, commands="command = cl.exe /c x.cpp"):
    """An uncached build tree that made the binaries staged in tmp."""
    tree = tmp / "build64-release"
    (tree / "out/tools/editor_launcher").mkdir(parents=True, exist_ok=True)
    (tree / "CMakeCache.txt").write_text(config)
    (tree / "build.ninja").write_text(commands)
    for name, built in cre.BUILT.items():
        if (tmp / name).is_file():
            (tree / built).write_bytes((tmp / name).read_bytes())
    return tree


@pytest.fixture(autouse=True)
def own_release_tree(tmp_path, monkeypatch):
    monkeypatch.setattr(cre, "RELEASE_TREE", tmp_path / "build64-release")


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


@pytest.mark.parametrize("name", ["mc2.exe", "Mission Editor.exe", "crashpad_handler.exe"])
def test_a_binary_of_another_tree_is_refused(tmp_path, name):
    """12-22: the shared compile cache handed out an object of an old header. The everyday tree uses it, so its exes are not for a release."""
    (tmp_path / "crashpad_handler.exe").write_bytes(b"MZ handler")
    stage(tmp_path)
    assert cre.problems(tmp_path) == []
    with open(tmp_path / name, "ab") as f:
        f.write(b"built elsewhere")
    bad = cre.problems(tmp_path)
    assert len(bad) == 1 and name in bad[0] and "compile cache" in bad[0]


@pytest.mark.parametrize("config, commands", [
    ("X:BOOL=1\nMC2_COMPILE_CACHE:BOOL=ON\n", "cl.exe"), ("MC2_COMPILE_CACHE:BOOL=OFF\nCMAKE_CXX_COMPILER_LAUNCHER:UNINITIALIZED=ccache\n", "cl.exe"),
    (UNCACHED, "command = python cc_launcher.py A:/x A:/tools/sccache/sccache.exe cl.exe")])
def test_a_release_tree_with_a_compile_cache_is_refused(tmp_path, config, commands):
    stage(tmp_path)
    release_tree(tmp_path, config, commands)
    bad = cre.problems(tmp_path)
    assert len(bad) == 1 and "through the compile cache" in bad[0]


def test_no_release_tree_is_refused(tmp_path):
    stage(tmp_path)
    (tmp_path / "build64-release/build.ninja").unlink()
    bad = cre.problems(tmp_path)
    assert len(bad) == 1 and "MC2_COMPILE_CACHE=0" in bad[0]


def test_release_script_always_builds_and_checks_the_editor():
    s = (REPO / "scripts" / "build_release.sh").read_text()
    assert s.index("ninja_build.py mc2_editor_launcher") < s.index('check_release_editor.py" "$DEPLOY"')
    assert "MC2_RELEASE_STALE_EDITOR_OK" not in s
    assert "MC2_COMPILE_CACHE=0 MC2_NINJA_TREE=build64-release py -3 scripts/ninja_build.py mc2_editor_launcher" in s
    assert "build64-ninja" not in s   # the everyday tree compiles through the cache
