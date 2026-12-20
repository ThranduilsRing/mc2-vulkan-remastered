"""Every source the engine adds for the Assimp importer must also be linked into tg_import_dump (the pinned kit importer).

A miss only shows as "pinned kit importer build failed" at deploy time; this fails the merge gate instead."""
from pathlib import Path
import re

REPO = Path(__file__).resolve().parents[2]


def engine_importer_sources():
    text = (REPO / "mclib/CMakeLists.txt").read_text(encoding="utf-8")
    block = text[text.index("if(ENABLE_ASSIMP_IMPORTER)"):]
    block = block[:block.index("endif()")]
    return set(re.findall(r"([\w/]+\.cpp)", block))


def test_tgdump_links_every_engine_importer_source():
    cmake = (REPO / "tools/tg_import_dump/CMakeLists.txt").read_text(encoding="utf-8")
    linked = set(re.findall(r"\$\{MC2_ROOT\}/mclib/([\w/]+\.cpp)", cmake))
    sources = engine_importer_sources()
    assert sources
    assert not sources - linked, f"tools/tg_import_dump/CMakeLists.txt misses: {sorted(sources - linked)}"
