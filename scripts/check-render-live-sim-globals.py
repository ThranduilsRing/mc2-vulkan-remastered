#!/usr/bin/env python3
"""The draw side never reads the live sim clock globals `turn` / `scenarioTime`.

With the sim tick overlapped (MC2_SIM_OVERLAP) the worker writes both while Main draws, so a draw-side read is a data race
(tsan-overlap-1: 11 pairs, 3 of them these globals). Draw code reads mc2::render_view::clock() (frozen at the extract) or
mc2::overlap::g_extractedTick (any-thread diagnostics) instead. The scan covers the render translation units below and the
draw-only functions in the mixed files; a hit fails unless it is in KNOWN (a live read that still needs its own fix).
Exit 0 = PASS.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WHOLE_FILES = [
    "mclib/mech3d_render.cpp", "mclib/gvactor_render.cpp", "mclib/bdactor_render.cpp", "mclib/terrain_render.cpp",
    "code/weaponbolt_render.cpp", "code/gametacmap.cpp", "code/controlgui_render.cpp", "GameOS/gameos/vk_render_infra.cpp",
]
# The pilot's presentation entry points (Main): the HUD, the frame input sampler, the camera and the session check they share.
# The tick-side twin validateSessionSim is deliberately not listed: it is the one place the session reads the live clock.
FUNCTIONS = [("code/pilot_drive.cpp", rf"\b{name}\s*\(") for name in
             ("drawHud", "sampleFrameInput", "updateCamera", "validateSessionPresentation", "validateSessionAt")]
# Live reads that still exist: (file, stripped line text). Each needs a snapshot of its own, then leaves this list.
KNOWN: set[tuple[str, str]] = set()
LIVE = re.compile(r"(?<![\w.>:])(?:::)?(turn|scenarioTime)\b(?!\s*\()")   # not a member (x.turn, p->turn, T::turn); ::turn is the global

# Blanked before scanning, in order: block comment, line comment, raw string, string, char literal. A brace or a word inside any
# of them must not reach function_bodies() (its brace count) or LIVE. The char literal covers '{', '}', '\n', '\x41'.
_BLANK = re.compile(r"""/\*.*?\*/|//[^\n]*|R"([^()\\ \n]{0,16})\(.*?\)\1"|"(?:\\.|[^"\\\n])*"|'(?:\\[^'\n]*|[^'\\\n])'""", re.S)


def strip(text: str) -> str:
    return _BLANK.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)


def function_bodies(code: str, name_re: str):
    for m in re.finditer(name_re, code):
        brace, semi = code.find("{", m.end()), code.find(";", m.end())
        if brace < 0 or (0 <= semi < brace):
            continue
        depth, i = 0, brace
        while i < len(code):
            depth += (code[i] == "{") - (code[i] == "}")
            if depth == 0:
                break
            i += 1
        yield code.count("\n", 0, brace), code[brace:i + 1]


def hits(text: str, line_offset: int = 0):
    for i, line in enumerate(text.split("\n")):
        for m in LIVE.finditer(line):
            yield line_offset + i, m.group(1)


def scan(root: Path) -> list[str]:
    raw_lines: dict[str, list[str]] = {}
    fails: list[str] = []

    def report(rel: str, lineno: int, var: str) -> None:
        text = raw_lines[rel][lineno].strip()
        if (rel, text) not in KNOWN:
            fails.append(f"{rel}:{lineno + 1}: draw side reads live `{var}` (use render_view::clock() / overlap::g_extractedTick)")

    for rel in WHOLE_FILES:
        p = root / rel
        if not p.exists():
            fails.append(f"{rel}: listed in WHOLE_FILES but missing (renamed or split? update the list: a skipped file is an unchecked file)")
            continue
        src = p.read_text(encoding="utf-8", errors="replace")
        raw_lines[rel] = src.split("\n")
        for lineno, var in hits(strip(src)):
            report(rel, lineno, var)
    for rel, name_re in FUNCTIONS:
        p = root / rel
        if not p.exists():
            fails.append(f"{rel}: listed in FUNCTIONS but missing (renamed or split? update the list: a skipped file is an unchecked file)")
            continue
        src = p.read_text(encoding="utf-8", errors="replace")
        raw_lines[rel] = src.split("\n")
        bodies = list(function_bodies(strip(src), name_re))
        if not bodies:
            fails.append(f"{rel}: no function body matches {name_re!r} (renamed? update FUNCTIONS: the scan would pass vacuously)")
        for off, body in bodies:
            for lineno, var in hits(body, off):
                report(rel, lineno, var)
    return fails


def main() -> int:
    fails = scan(ROOT)
    for f in fails:
        print("FAIL " + f)
    if not fails and "--quiet" not in sys.argv:
        print("render-live-sim-globals: PASS")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
