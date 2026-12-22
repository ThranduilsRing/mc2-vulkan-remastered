"""importer_source_key must change when the importer's vendored headers (3rdparty/include, tracy), the cmake modules it includes or a setting it
reads change, and must not change with a setting it does not read."""
import subprocess
import sys
from pathlib import Path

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
