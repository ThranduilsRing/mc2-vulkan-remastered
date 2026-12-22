"""tools/check_ubo_layout.py fails when a row compared nothing or left a field out (954: the shoreline row matched no name at all and printed
"OK (3 cross-checked fields"; the fog row read a header that the shader does not include)."""
import re
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools"))
import check_ubo_layout as ubo  # noqa: E402
import console_child  # noqa: E402


def _pair(tmp_path, cpp, shader, *extra):
    (tmp_path / "s.cpp").write_text("struct B {\n" + cpp + "\n};\n", encoding="utf-8")
    (tmp_path / "s.slang").write_text("struct B {\n" + shader + "\n};\n", encoding="utf-8")
    code, lines = ubo.check_pair("row", str(tmp_path / "s.cpp"), "B", str(tmp_path / "s.slang"), "B", *extra)
    return code, "\n".join(lines)


def test_a_row_that_matches_no_name_fails(tmp_path):
    code, text = _pair(tmp_path, "float size[2]; // off 0\nfloat time; // off 8", "float2 fxSize;\nfloat fxTime;")
    assert code == 1 and "size" in text and "time" in text and "OK" not in text


def test_a_row_of_padding_only_compared_nothing(tmp_path):
    code, text = _pair(tmp_path, "float _pad0; // off 0", "float _pad0;")
    assert code == 1 and "compared nothing" in text


def test_a_cpp_name_missing_in_the_shader_fails_but_padding_may_differ(tmp_path):
    code, text = _pair(tmp_path, "float a; // off 0\nfloat gone; // off 4", "float a;")
    assert code == 1 and "gone" in text
    code, text = _pair(tmp_path, "float a; // off 0\nfloat _pad0; // off 4\nint _pad1, _pad2;", "float a;")
    assert code == 0 and "OK (1 cross-checked fields" in text


def test_a_shader_name_missing_in_the_cpp_struct_fails(tmp_path):
    code, text = _pair(tmp_path, "float a; // off 0", "float a;\nfloat added;\nfloat _pad0;")
    assert code == 1 and "added" in text and "_pad0" not in text


def test_plain_int_fields_are_compared(tmp_path):
    code, text = _pair(tmp_path, "float a; // off 0\nint on; // off 8", "float a;\nint on;")
    assert code == 1 and "on: GLSL(computed)=4 C++(stated)=8" in text


@pytest.mark.parametrize("member", ["float b;", "float b;   // no offset said", "half b;  // off 4", "float b; float c;  // off 4"])
def test_a_cpp_member_that_cannot_be_compared_is_an_error_not_a_skip(tmp_path, member):
    code, text = _pair(tmp_path, "float a; // off 0\n" + member, "float a;")
    assert code == 2 and "b" in text and "OK" not in text


def test_a_name_map_compares_the_two_names(tmp_path):
    names = {"size": "fxSize", "time": "fxTime"}
    cpp = "float size[2]; // off 0\nfloat time; // off 8"
    assert _pair(tmp_path, cpp, "float2 fxSize;\nfloat fxTime;", names)[0] == 0
    code, text = _pair(tmp_path, cpp, "float2 fxSize;\nfloat moved;\nfloat fxTime;\n", names)
    assert code == 1 and "time" in text and "GLSL(computed)=12 C++(stated)=8" in text and "moved" in text


def test_a_name_map_entry_that_names_no_field_fails(tmp_path):
    code, text = _pair(tmp_path, "float a; // off 0", "float a;", {"old": "a"})
    assert code == 1 and "old" in text


def test_a_declared_tail_passes_only_behind_the_last_shader_member(tmp_path):
    cpp = "float a; // off 0\nfloat b; // off 4\nfloat tail; // off 8"
    assert _pair(tmp_path, cpp, "float a;\nfloat b;", None, ("tail",))[0] == 0
    code, text = _pair(tmp_path, cpp, "float a;\nfloat b;\nfloat tail;", None, ("tail",))      # the shader declares it now: compare it
    assert code == 1 and "tail" in text
    code, text = _pair(tmp_path, "float a; // off 0\nfloat hole; // off 4\nfloat b; // off 8", "float a;\nfloat _pad0;\nfloat b;", None, ("hole",))
    assert code == 1 and "hole" in text
    code, text = _pair(tmp_path, "float a; // off 0", "float a;", None, ("renamed",))
    assert code == 1 and "renamed" in text


def test_the_fog_row_reads_the_file_the_shader_includes():
    row = next(r for r in ubo.REGISTRY if r[0] == "postfog_edge")
    folder = ROOT / "shaders" / "vulkan"
    includes = re.findall(r'^\s*#include\s+"([^"]+)"', (folder / "edge_fog.frag.slang").read_text(encoding="utf-8"), re.M)
    assert (ROOT / row[3]).resolve() in [(folder / name).resolve() for name in includes]


def test_every_live_row_passes_and_says_how_many_names_it_compared():
    run = console_child.run_console(subprocess.run, [sys.executable, str(ROOT / "tools" / "check_ubo_layout.py")], cwd=str(ROOT),
                                    capture_output=True, text=True, timeout=120)
    counts = {m[1]: int(m[2]) for m in re.finditer(r"^\[(\w+)\] OK \((\d+) cross-checked fields", run.stdout, re.M)}
    assert run.returncode == 0, run.stdout + run.stderr
    assert set(counts) == {row[0] for row in ubo.REGISTRY}
    assert counts["screenfx_shore"] == 2 and min(counts.values()) >= 1
