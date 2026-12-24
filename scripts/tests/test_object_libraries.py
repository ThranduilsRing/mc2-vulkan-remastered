"""1131: a build no longer copies every object into big static libraries. mclib, gameos and gameos_editor are OBJECT libraries (about 1.1 GB of
archives a full build wrote only to copy objects); gameos_main stays STATIC (mc2_mod_load brings its own main()). A static library that links an
object library archives all of its objects, so none may."""
from __future__ import annotations

import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
OBJECT_LIBS = ("mclib", "gameos", "gameos_editor")


def _cmake_files():
    for p in sorted([*ROOT.rglob("CMakeLists.txt"), *ROOT.rglob("*.cmake")]):
        rel = p.relative_to(ROOT).parts
        if rel[0] in ("3rdparty", "build", "out", ".git") or rel[0].startswith("build"):
            continue
        yield p


def _calls(text: str, command: str):
    """Arguments of every `command(...)` call (comments stripped, no nested parentheses in the calls checked here)."""
    text = re.sub(r"#[^\n]*", "", text)
    for m in re.finditer(rf"\b{command}\s*\(([^()]*(?:\([^()]*\)[^()]*)*)\)", text):
        yield m.group(1).split()


def _add_library_args(name: str) -> list[str]:
    found = [args for p in _cmake_files() for args in _calls(p.read_text(encoding="utf-8"), "add_library") if args and args[0] == name]
    assert len(found) == 1, f"{name}: {len(found)} add_library calls"
    return found[0]


@pytest.mark.parametrize("name", OBJECT_LIBS)
def test_the_large_libraries_are_object_libraries(name):
    assert _add_library_args(name)[1] == "OBJECT"


def test_gameos_main_stays_a_static_library():
    assert _add_library_args("gameos_main")[1] == "STATIC"


def test_no_static_library_archives_an_object_library():
    static = set()
    texts = {p: p.read_text(encoding="utf-8") for p in _cmake_files()}
    for text in texts.values():
        # no type word means STATIC (BUILD_SHARED_LIBS is off here)
        not_archives = ("OBJECT", "INTERFACE", "IMPORTED", "ALIAS")
        static |= {args[0] for args in _calls(text, "add_library") if len(args) > 1 and args[1] not in not_archives}
    bad = []
    for p, text in texts.items():
        for args in _calls(text, "target_link_libraries"):
            if args and args[0] in static and set(args[1:]) & set(OBJECT_LIBS):
                bad.append(f"{p.relative_to(ROOT).as_posix()}: {' '.join(args)}")
    assert not bad, bad


def test_no_link_launcher_on_an_object_library():
    text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    for args in _calls(text, "mc2_link_priority"):
        assert not set(args) & set(OBJECT_LIBS), args
