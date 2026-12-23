#!/usr/bin/env python3
"""1132: the editor's graphics:: definitions match the declarations in gos_render.h.

EditRel links editor/EditorGosRender.cpp and editor/EditorGameOS.cpp in place of gos_render.cpp. When gos_render.h
changes a signature and the editor keeps the old one, the game links and the editor fails with LNK2019 (841dd92045
gave resize_window a fourth parameter; the editor stayed red until 1132). The merge gate's editor build is advisory
and skipped on hosts without MFC, so this row compares the text instead: for each graphics:: function DEFINED in one
of the editor files and declared in the header, the return type and parameter types must be equal, with parameter
names, defaults and comments stripped. Functions the editor does not define (they live in gos_render.cpp,
gos_crashpad.cpp, gameos_input.cpp) are not checked. Exit 0 = PASS.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEADER = "GameOS/gameos/gos_render.h"
EDITOR_FILES = ["editor/EditorGosRender.cpp", "editor/EditorGameOS.cpp"]
ALIASES = {"RenderWindowHandle": ["RenderWindow", "*"]}
SPECIFIERS = {"inline", "static", "constexpr", "extern", "virtual", "explicit"}
BUILTIN = {"void", "bool", "char", "short", "int", "long", "float", "double", "signed", "unsigned"}
FUNC = re.compile(r"^(?P<ret>.*?)\b(?P<name>[A-Za-z_]\w*)\s*\((?P<params>.*)\)\s*(?:const\s*)?(?:noexcept\s*)?$", re.S)


def strip(text: str) -> str:
    """Comments, string/char literals and preprocessor lines become spaces; newlines stay so offsets keep their line."""
    def blank(m: re.Match) -> str:
        return re.sub(r"[^\n]", " ", m.group(0))
    return re.sub(r"/\*.*?\*/|//[^\n]*|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'|^[ \t]*#[^\n]*",
                  blank, text, flags=re.S | re.M)


def _close(code: str, i: int) -> int:
    """Index of the brace that closes the one at i."""
    depth = 0
    for j in range(i, len(code)):
        if code[j] == "{":
            depth += 1
        elif code[j] == "}":
            depth -= 1
            if depth == 0:
                return j
    return len(code)


def namespace_bodies(code: str):
    """(start, end) of each `namespace graphics { ... }` body."""
    for m in re.finditer(r"\bnamespace\s+graphics\s*\{", code):
        brace = m.end() - 1
        yield brace + 1, _close(code, brace)


def _split_top(text: str) -> list[str]:
    parts, depth, cur = [], 0, ""
    for ch in text:
        if ch in "(<[{":
            depth += 1
        elif ch in ")>]}":
            depth -= 1
        if ch == "," and depth == 0:
            parts.append(cur)
            cur = ""
        else:
            cur += ch
    if cur.strip():
        parts.append(cur)
    return parts


def _type_tokens(text: str) -> list[str]:
    out = []
    for tok in re.findall(r"::|\w+|[*&<>,\[\]]|\.\.\.", text):
        out += ALIASES.get(tok, [tok])
    return out


def param_type(param: str) -> str:
    depth = 0
    for i, ch in enumerate(param):
        if ch in "(<[{":
            depth += 1
        elif ch in ")>]}":
            depth -= 1
        elif ch == "=" and depth == 0:
            param = param[:i]
            break
    toks = re.findall(r"::|\w+|[*&<>,\[\]]|\.\.\.", param)
    if len(toks) > 1 and re.fullmatch(r"[A-Za-z_]\w*", toks[-1]) and toks[-1] not in BUILTIN \
            and toks[-2] != "::" and toks[-1] != "const":
        toks = toks[:-1]   # the parameter name
    return " ".join(_type_tokens(" ".join(toks)))


def signature(ret: str, params: str) -> tuple[str, tuple[str, ...]]:
    ret_toks = [t for t in _type_tokens(ret) if t not in SPECIFIERS]
    plist = [param_type(p) for p in _split_top(params)]
    if plist == ["void"]:
        plist = []
    return " ".join(ret_toks), tuple(plist)


def functions(code: str, want_definitions: bool | None) -> list[tuple[str, int, bool, tuple[str, tuple[str, ...]]]]:
    """(name, line, is_static, signature) for each function at namespace scope in graphics::. Definitions end in `{`,
    declarations in `;`; want_definitions picks which, or both when None."""
    found = []
    for start, end in namespace_bodies(code):
        i, stmt = start, start
        while i < end:
            ch = code[i]
            if ch in "{;":
                raw = code[stmt:i]
                head = raw.strip()
                is_def = ch == "{"
                m = FUNC.match(head) if head and not re.match(r"(struct|class|enum|union|namespace|using|template)\b",
                                                              head) else None
                if m and m.group("ret").strip() and "=" not in m.group("ret") \
                        and (want_definitions is None or is_def == want_definitions):
                    off = stmt + len(raw) - len(raw.lstrip()) + m.start("name")
                    found.append((m.group("name"), code.count("\n", 0, off) + 1, "static" in m.group("ret").split(),
                                  signature(m.group("ret"), m.group("params"))))
                if is_def:
                    i = _close(code, i)
                stmt = i + 1
            elif ch == "}":
                stmt = i + 1
            i += 1
    return found


def show(name: str, sig: tuple[str, tuple[str, ...]]) -> str:
    return f"{sig[0]} graphics::{name}({', '.join(sig[1])})"


def mismatches(header_code: str, editor_codes: dict[str, str], header_label: str = HEADER) -> list[str]:
    declared: dict[str, list[tuple[int, tuple[str, tuple[str, ...]]]]] = {}
    for name, line, _static, sig in functions(header_code, None):
        declared.setdefault(name, []).append((line, sig))
    out = []
    for label, code in editor_codes.items():
        for name, line, is_static, sig in functions(code, True):
            if is_static or name not in declared or any(sig == s for _l, s in declared[name]):
                continue
            hline, hsig = declared[name][0]
            out.append(f"{label}:{line}: {show(name, sig)} does not match {header_label}:{hline}: {show(name, hsig)}")
    return out


def scan(root: Path) -> list[str]:
    read = lambda rel: strip((root / rel).read_text(encoding="utf-8", errors="replace"))
    return mismatches(read(HEADER), {rel: read(rel) for rel in EDITOR_FILES})


def main() -> int:
    fails = scan(ROOT)
    for f in fails:
        print("FAIL " + f)
    if not fails and "--quiet" not in sys.argv:
        print("editor-render-api: PASS")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
