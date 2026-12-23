"""importer_source_key must change when the importer's vendored headers (3rdparty/include, tracy), the cmake modules it includes or a setting it
reads change, and must not change with a setting it does not read or a file that cmake generates in a build tree."""
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import kit_payload as kit
import console_child  # noqa: E402


def _git(root, *args):
    console_child.run_console(subprocess.run, ["git", "-C", str(root), "-c", "user.name=t", "-c", "user.email=t@t", *args], check=True,
                   capture_output=True)


@pytest.fixture
def repo(tmp_path):
    for rel, body in {
        "tools/tg_import_dump/CMakeLists.txt": "# importer\n",
        "tools/tg_import_dump/main.cpp": "int main(){}\n",
        "3rdparty/include/a.h": "// a\n",
        "3rdparty/tracy/tracy/Tracy.hpp": "// t\n",
        "3rdparty/assimp/x.cpp": "// x\n",
        "cmake/Mc2Standalone.cmake": "# m\n",
    }.items():
        p = tmp_path / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body)
    _git(tmp_path, "init", "-q")
    _git(tmp_path, "add", "-A")
    _git(tmp_path, "commit", "-q", "-m", "base")
    return tmp_path


@pytest.mark.parametrize("rel", ["3rdparty/include/a.h", "3rdparty/tracy/tracy/Tracy.hpp", "cmake/Mc2Standalone.cmake"])
def test_key_changes_with_vendored_and_cmake_inputs(repo, rel):
    before = kit.importer_source_key(repo)
    (repo / rel).write_text("// changed\n")
    _git(repo, "commit", "-q", "-am", "edit")
    assert kit.importer_source_key(repo) != before


ROWS = 'G("MC2_USED", Bool, false, "code", "", "u", inherits("MC2_PARENT")),\nG("MC2_OTHER", Int, 1, "code", "", "o"),\n'
OPTIONS = """struct RenderOptions {
    int used = 2; // 0..2
    bool viaHelper = true;
    // what other does
    int other = 1;
};
inline constexpr Option kOptions[] = {
    detail::longOpt ("Used", &RenderOptions::used, 0, 2),
    detail::boolOpt ("ViaHelper", &RenderOptions::viaHelper),
    detail::longOpt ("Other", &RenderOptions::other, 0, 1),
};
inline bool helper() { return current().viaHelper; }
"""
IMPORTER = 'int main() { return gate::get<"MC2_USED">() + options::current().used + options::helper(); }\n'


@pytest.fixture
def settings_repo(repo, monkeypatch):
    """The importer's compiled files are main.cpp, both gate lists and the options header (its CMakeLists names them)."""
    for rel, body in {
        "tools/tg_import_dump/CMakeLists.txt": "".join("${MC2_ROOT}/Gates/%s\n" % n for n in ("gate_index.gen.h", "render_options.h")),
        "tools/tg_import_dump/main.cpp": IMPORTER,
        "Gates/gate_rows_0.inc": ROWS,
        "Gates/gate_rows_1.inc": 'G("MC2_PARENT", Bool, true, "code", "", "p"),\n',
        "Gates/gate_index.gen.h": '{"MC2_USED"}\n',
        "Gates/render_options.h": OPTIONS,
    }.items():
        (repo / rel).parent.mkdir(parents=True, exist_ok=True)
        (repo / rel).write_text(body)
    return repo


@pytest.mark.parametrize("rel,old,new", [
    ("Gates/gate_rows_0.inc", 'G("MC2_OTHER"', 'G("MC2_NEW", Bool, false, "vk", "", "n"),\nG("MC2_OTHER"'),
    ("Gates/gate_rows_0.inc", "Int, 1", "Int, 2"),
    ("Gates/gate_index.gen.h", "\n", '\n{"MC2_NEW"}\n'),
    ("Gates/render_options.h", "    // what other does\n", "    // what new does\n    bool added = false;  // n\n"),
    ("Gates/render_options.h", "other = 1", "other = 0"),
    ("Gates/render_options.h", "::other, 0, 1),", '::other, 0, 9),\n    detail::boolOpt ("Added", &RenderOptions::added),'),
])
def test_a_setting_the_importer_does_not_read_keeps_the_key(settings_repo, rel, old, new):
    before = kit.importer_source_key(settings_repo)
    text = (settings_repo / rel).read_text()
    assert old in text
    (settings_repo / rel).write_text(text.replace(old, new))
    assert kit.importer_source_key(settings_repo) == before


@pytest.mark.parametrize("rel,old,new", [
    ("Gates/gate_rows_0.inc", '"MC2_USED", Bool, false', '"MC2_USED", Bool, true'),
    ("Gates/gate_rows_1.inc", "true", "false"),                                # the parent of a setting it reads
    ("Gates/render_options.h", "used = 2", "used = 1"),
    ("Gates/render_options.h", "::used, 0, 2", "::used, 0, 3"),
    ("Gates/render_options.h", "viaHelper = true", "viaHelper = false"),       # read by a function of the header itself
    ("Gates/render_options.h", "return current()", "return !current()"),
])
def test_a_setting_the_importer_reads_changes_the_key(settings_repo, rel, old, new):
    before = kit.importer_source_key(settings_repo)
    text = (settings_repo / rel).read_text()
    assert old in text
    (settings_repo / rel).write_text(text.replace(old, new))
    assert kit.importer_source_key(settings_repo) != before


def test_the_option_lines_are_recognised_in_the_real_header():
    """If the header's layout changes, unread options would silently count as code again and every new one would recook the trees."""
    root = Path(__file__).resolve().parents[2]
    read = kit._settings_read(root, {kit.OPTIONS_HEADER, "mclib/vfs.cpp"})
    assert "option remasteredBuildings" in read and "option baseQuality" in read and "option cursorSize" not in read
    assert "cursorSize" not in read[kit.OPTIONS_HEADER]
    assert "MC2_ACTIVE_MOD" in read and "MC2_WATER_SHORE_MODE" not in read


REVISION = "build-cc-tgdump/out/3rdparty/assimp/include/assimp/revision.h"
BUILT_FROM = ["mclib/tgl.h", "3rdparty/zlib/zlib.h", "Platform/win32/System.cpp", "Platform/System/CMakeLists.txt"]
NINJA = {
    "deps": ("main.cpp.obj: #deps 4, deps mtime 1 (VALID)\n    ../mclib/tgl.h\n    ../3rdparty/zlib/zlib.h\n    C:/SDK/windows.h\n"
             "    out/3rdparty/assimp/include/assimp/revision.h\n    ../build-cc-tests/out/3rdparty/zlib/zconf.h\n"),
    "inputs": ('main.cpp.obj\nCMakeCache.txt\n{root}/tools/tg_import_dump/main.cpp\n{root}/Platform/win32/System.cpp\n'
               '"{root}/Platform/System/CMakeLists.txt"\n'),
}


@pytest.fixture
def built(repo, monkeypatch):
    """The repo with a built importer tree. The fake ninja lists what the real one does (12-22): generated headers of both build trees too."""
    import configure_ninja as cn
    for rel in (*BUILT_FROM, REVISION, "build-cc-tests/out/3rdparty/zlib/zconf.h", "build-cc-tgdump/.ninja_deps"):
        (repo / rel).parent.mkdir(parents=True, exist_ok=True)
        (repo / rel).write_text(f"// {rel}\n")
    answers = {k: (0, v) for k, v in NINJA.items()}
    real = subprocess.run

    def run(command, **kwargs):
        if command[0] != cn.NINJA:
            return real(command, **kwargs)
        rc, out = answers[command[4]]
        return SimpleNamespace(returncode=rc, stdout=out.replace("{root}", Path(command[2]).parent.as_posix()), stderr="ninja: error")
    monkeypatch.setattr(subprocess, "run", run)
    return SimpleNamespace(root=repo, answers=answers, key=lambda root=repo: kit.importer_source_key(root, root / "build-cc-tgdump"))


def test_two_trees_that_differ_only_in_generated_headers_and_line_ends_share_one_key(built, tmp_path_factory):
    other = tmp_path_factory.mktemp("other") / "wt"
    shutil.copytree(built.root, other)
    (other / REVISION).write_text('#define GitBranch "claude/another-lane"\n')
    shutil.rmtree(other / "build-cc-tests")      # a tree without the test build
    for rel, end in (("mclib/tgl.h", b"\r\n"), ("Platform/win32/System.cpp", b"\n")):
        (other / rel).write_bytes((other / rel).read_bytes().replace(b"\r\n", b"\n").replace(b"\n", end))
    assert built.key(other) == built.key()


@pytest.mark.parametrize("rel", ["tools/tg_import_dump/main.cpp", *BUILT_FROM])
def test_a_changed_importer_input_changes_the_key(built, rel):
    before = built.key()
    (built.root / rel).write_text("// changed\n")
    assert built.key() != before


@pytest.mark.parametrize("lose", [
    lambda b: (b.root / "mclib/tgl.h").unlink(),
    lambda b: (b.root / "tools/tg_import_dump/CMakeLists.txt").unlink(),
    lambda b: b.answers.update(deps=(0, "")),
    lambda b: b.answers.update(inputs=(1, NINJA["inputs"])),
    lambda b: (_git(b.root, "rm", "-rq", "--cached", "3rdparty/assimp"), _git(b.root, "commit", "-qm", "gone")),
], ids=["header", "cmake", "no deps log", "ninja fails", "vendored tree id"])
def test_a_missing_key_input_is_an_error_not_a_key(built, lose):
    built.key()
    lose(built)
    with pytest.raises(ValueError, match="importer source key"):
        built.key()


@pytest.fixture
def shared(built, tmp_path, monkeypatch):
    """The importer of `built` in the shared cache; -> (its key, a second tree with the same sources and nothing built)."""
    monkeypatch.setenv("MC2_COOK_CACHE", str(tmp_path / "cook"))
    tree = built.root / "build-cc-tgdump"
    (tree / "tg_import_dump.exe").write_bytes(b"importer")
    (tree / "SDL3.dll").write_bytes(b"dll")
    kit.share_importer(built.root, tree / "tg_import_dump.exe", built.key())
    other = tmp_path / "other"
    shutil.copytree(built.root, other, ignore=shutil.ignore_patterns("build-cc-*"))
    return built.key(), other


def test_a_second_tree_with_the_same_sources_builds_no_importer(shared):
    """12-23: a lane's deploy waited 490 s in the build line for an importer that then cooked nothing."""
    key, other = shared
    tool, got = kit.ready_importer(other)
    assert got == key and tool.read_bytes() == b"importer" and (tool.parent / "SDL3.dll").read_bytes() == b"dll"


@pytest.mark.parametrize("change", ["tools/tg_import_dump/main.cpp", "tools/tg_import_dump/new.cpp", *BUILT_FROM])
def test_a_tree_with_another_source_builds_its_own_importer(shared, change):
    _, other = shared
    (other / change).write_text("// changed\n")
    assert kit.ready_importer(other) is None


def test_a_new_header_that_may_be_found_first_is_not_overlooked(shared, built):
    """It changes no file of the stored list; the include order may take it before the one of the same name that was compiled in."""
    key, other = shared
    (other / "mclib/unrelated.h").write_text("// no compile opened one of this name\n")
    assert kit.ready_importer(other)[1] == key
    (other / "GameOS/include").mkdir(parents=True, exist_ok=True)
    (other / "GameOS/include/TGL.h").write_text("// new\n")
    assert kit.ready_importer(other) is None


@pytest.mark.parametrize("harm", ["exe", "missing input", "list"])
def test_a_damaged_or_unfit_stored_importer_is_not_used(shared, harm):
    key, other = shared
    store = kit.cook_cache_root() / "importers" / key
    if harm == "exe":
        (store / "tg_import_dump.exe").write_bytes(b"half")
    elif harm == "list":
        (store / "inputs.json").write_text("{")
    else:
        (other / "mclib/tgl.h").unlink()
    assert kit.ready_importer(other) is None


def test_only_the_newest_importers_are_kept(shared, built):
    store = kit.cook_cache_root() / "importers"
    share = lambda name: kit.share_importer(built.root, built.root / "build-cc-tgdump/tg_import_dump.exe", name)  # noqa: E731
    kept = lambda: {p.parent.name for p in store.glob("*/inputs.json")}  # noqa: E731
    before = len(kept())
    for i in range(kit.IMPORTER_KEEP + 2):
        share(f"k{i}")
    assert len(kept()) == before + kit.IMPORTER_KEEP + 2   # used today: a deploy may be about to run one
    past = time.time() - kit.IMPORTER_IN_USE_S - 60
    for i in range(4):
        os.utime(store / f"k{i}/inputs.json", (past - i, past - i))
    share("last")
    left = kept()
    assert "last" in left and not {"k2", "k3"} & left and len(left) >= kit.IMPORTER_KEEP
