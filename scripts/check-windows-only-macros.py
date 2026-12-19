#!/usr/bin/env python3
"""check-windows-only-macros -- portable engine code must not use Windows-SDK-only constants the platform shim does not provide.

WHY
---
12-18: code/logisticsdata_modify.cpp compared a FitIniFile::create result with NO_ERROR (winerror.h). MSVC builds it, clang on the
Mac does not: the Mac farm build of main went red (e4b80ce4) and nobody saw it until the farm reported. The project's own portable
success code is NO_ERR (mclib/dstd.h).

RULE
----
In the portable source dirs (PORTABLE_DIRS), a WIN_ONLY token outside a Windows-only preprocessor branch (#ifdef _WIN32 / _MSC_VER /
WIN32 / _WIN64, #ifndef LINUX_BUILD, and their #else twins) is a violation. A token the project itself #defines outside such a branch
(a shim) is not Windows-only and is skipped, but only in a file that defines it or #includes the shim header (directly or
transitively, outside Windows-only branches; headers resolved by file name). A line may opt out with `// win-only: ok <why>`.

USAGE
-----
  py -3 scripts/check-windows-only-macros.py           # exit 1 on violation, one line per hit with the portable replacement
  py -3 scripts/check-windows-only-macros.py PATH...   # check only these files (tests)
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PORTABLE_DIRS = ("code", "mclib", "GameOS", "RenderCore", "RenderWorld", "Platform", "GameAdapters", "Gates", "GuiRuntime")
SKIP_DIRS = {"build", "out", "3rdparty", ".git", "node_modules"}
WIN_DIRS = {"win32", "win64", "windows", "msvc"}   # Windows-only source dirs (e.g. Platform/win32): never compiled on the Mac
EXTS = (".cpp", ".h", ".hpp", ".cc", ".inl")
#: token -> the portable replacement to name in the failure line
WIN_ONLY = {
    "NO_ERROR": "NO_ERR (mclib/dstd.h)",
    "ERROR_SUCCESS": "NO_ERR (mclib/dstd.h) or a 0 check",
    "ERROR_FILE_NOT_FOUND": "a portable errno / std::filesystem check",
    "ERROR_ALREADY_EXISTS": "a portable errno / std::filesystem check",
    "_countof": "std::size",
}
TOKEN_RE = re.compile(r"\b(" + "|".join(map(re.escape, WIN_ONLY)) + r")\b")
WIN_SYM = r"(?:_WIN32|_WIN64|WIN32|_MSC_VER|_WINDOWS)"
WIN_IF = re.compile(rf"^#\s*(?:ifdef\s+{WIN_SYM}\b|if\s+\(?\s*defined\s*\(?\s*{WIN_SYM}\s*\)?\s*\)?\s*$|if\s+{WIN_SYM}\s*$|ifndef\s+LINUX_BUILD\b)")
NOTWIN_IF = re.compile(rf"^#\s*(?:ifndef\s+{WIN_SYM}\b|if\s+!\s*defined\s*\(?\s*{WIN_SYM}\s*\)?\s*$|ifdef\s+LINUX_BUILD\b)")
DEFINE_RE = re.compile(r"^(?:#\s*define\s+(\w+)|(?:inline\s+)?(?:static\s+)?(?:constexpr|const)\s+[\w:]+\s+(\w+)\s*=)")
INCLUDE_RE = re.compile(r'^#\s*include\s*[<"]([^>"]+)[>"]')
OPT_OUT = "win-only: ok"


def strip_comments(line, in_block):
    """-> (code text without // and /* */ comments or string literals, still-in-block-comment)."""
    out, i, n = [], 0, len(line)
    while i < n:
        if in_block:
            j = line.find("*/", i)
            if j < 0:
                return "".join(out), True
            i, in_block = j + 2, False
            continue
        c = line[i]
        if line.startswith("//", i):
            break
        if line.startswith("/*", i):
            in_block, i = True, i + 2
            continue
        if c == '"' or c == "'":
            j = i + 1
            while j < n and line[j] != c:
                j += 2 if line[j] == "\\" else 1
            out.append(c + c)
            i = j + 1
            continue
        out.append(c)
        i += 1
    return "".join(out), in_block


def scan(text, includes=None):
    """-> ([(lineno, token, line)] outside Windows-only branches, {tokens #defined outside them}); appends the names #included outside
    them to `includes` when given."""
    stack = []   # per open #if: "win" | "notwin" | "other", and whether we are in its #else
    hits, shims, in_block = [], set(), False
    for no, raw in enumerate(text.splitlines(), 1):
        code, in_block = strip_comments(raw, in_block)
        s = code.strip()
        if s.startswith("#"):
            d = re.sub(r"^#\s*", "#", s)
            if d.startswith("#if"):
                stack.append(["win" if WIN_IF.match(d) else "notwin" if NOTWIN_IF.match(d) else "other", False])
            elif d.startswith("#elif") and stack:
                stack[-1] = ["other", False]   # conservative: an #elif chain is judged like portable code
            elif d.startswith("#else") and stack:
                stack[-1][1] = True
            elif d.startswith("#endif") and stack:
                stack.pop()
        win = any((k == "win" and not e) or (k == "notwin" and e) for k, e in stack)
        if win:
            continue
        inc = s.startswith("#") and INCLUDE_RE.match(raw.strip())   # the raw line: strip_comments blanks the "name"
        if inc and includes is not None:
            includes.append(inc.group(1))
        m = DEFINE_RE.match(s)
        name = m and (m.group(1) or m.group(2))
        if name in WIN_ONLY:
            shims.add(name)
            continue
        if OPT_OUT in raw:
            continue
        for t in TOKEN_RE.findall(code):
            hits.append((no, t, raw.strip()))
    return hits, shims


def files(root):
    for d in PORTABLE_DIRS:
        for base, dirs, names in os.walk(os.path.join(root, d)):
            dirs[:] = [x for x in dirs if x not in SKIP_DIRS and not x.startswith("build") and x.lower() not in WIN_DIRS]
            for n in names:
                if n.endswith(EXTS):
                    yield os.path.join(base, n)


def _read(path, cache):
    """-> (hits, shims, includes) of one file, cached; None when unreadable."""
    key = os.path.normcase(os.path.abspath(path))
    if key not in cache:
        try:
            with open(path, encoding="utf-8", errors="replace") as f:
                inc = []
                cache[key] = (*scan(f.read(), inc), inc)
        except OSError:
            cache[key] = None
    return cache[key]


def reachable_shims(path, by_name, cache):
    """Tokens shimmed by `path` itself or by any header it #includes, transitively. An include resolves next to the including file,
    else by file name to every scanned file of that name (the build's include dirs are not modelled)."""
    seen, todo, shims = set(), [path], set()
    while todo:
        p = todo.pop()
        key = os.path.normcase(os.path.abspath(p))
        if key in seen:
            continue
        seen.add(key)
        info = _read(p, cache)
        if info is None:
            continue
        shims |= info[1]
        for name in info[2]:
            local = os.path.join(os.path.dirname(p), name)
            todo += [local] if os.path.isfile(local) else by_name.get(os.path.basename(name).lower(), [])
    return shims


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    paths = argv or list(files(ROOT))
    cache, by_name = {}, {}
    for p in paths:
        by_name.setdefault(os.path.basename(p).lower(), []).append(p)
    bad = []
    for p in paths:
        info = _read(p, cache)
        if info is None or not info[0]:
            continue
        shims = reachable_shims(p, by_name, cache)
        bad += [(p, *h) for h in info[0] if h[1] not in shims]
    for p, no, tok, line in bad:
        try:
            rel = os.path.relpath(p, ROOT).replace("\\", "/")
        except ValueError:   # another drive
            rel = p
        print(f"{rel}:{no}: Windows-only {tok} in portable code (breaks the Mac/clang build); use {WIN_ONLY[tok]}, "
              f"guard it with #ifdef _WIN32, or add `// {OPT_OUT} <why>`: {line[:120]}")
    if bad:
        print(f"[windows-only-macros] FAIL ({len(bad)} hit(s))")
        return 1
    print(f"[windows-only-macros] OK ({len(paths)} files)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
