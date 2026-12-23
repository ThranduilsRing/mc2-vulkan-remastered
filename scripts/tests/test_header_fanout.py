"""Headers that nearly every change touches stay out of the headers that nearly every object reads.

12-22: "cache misses without a reason" were header fan-out. Gates/render_options.h changed in 89 commits of a month and reached 382 of
1291 objects, 152 without the include in mclib/camera.h, which was there for one unused constant. A new option recompiled all of them in every lane."""
import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
INCLUDE = re.compile(r'^\s*#\s*include\s*["<]([^">]+)[">]', re.M)
FOLDERS = ("", "mclib/", "code/", "GameOS/include/", "GameOS/gameos/", "gui/")   # include directories that hold these headers


def closure(start):
    """{header: the header that includes it} of everything `start` reads from this checkout."""
    via, todo = {start: None}, [start]
    while todo:
        at = todo.pop()
        for name in INCLUDE.findall((ROOT / at).read_text(encoding="utf-8", errors="replace")):
            for folder in (at.rpartition("/")[0] + "/", *FOLDERS):
                path = (ROOT / (folder.lstrip("/") + name)).resolve()
                if path.is_file():
                    found = path.relative_to(ROOT).as_posix()
                    if found not in via:
                        via[found] = at
                        todo.append(found)
                    break
    return via


@pytest.mark.parametrize("hub", ["mclib/mclib.h", "mclib/camera.h", "code/gameobj.h", "code/objmgr.h"])
def test_the_player_options_table_is_not_part_of_a_hub_header(hub):
    via = closure(hub)
    assert len(via) > 20, "the include search found next to nothing"
    chain, at = [], "Gates/render_options.h"
    while at in via and at:
        chain.append(at)
        at = via[at]
    assert not chain, f"{' <- '.join(chain)}: include it in the .cpp files that read an option"
