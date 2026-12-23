#!/usr/bin/env python3
"""run_tools_tests.py -- the `tools_tests` check-contracts row.

WHY THIS EXISTS
---------------
scripts/tests/ is run by the `scripts_tests` row, but ~60 more pytest modules
live next to the tools they test (tools/terrain_beautify, tools/unit_converter,
tools/blender_pipeline, tests/smoke, tests/terrain_gen, ...). Nothing ran them,
so they could rot green-by-omission (see the SCRIPTS-TESTS-WIRE-1 note in
check-contracts.sh). Owner ruling 2026-10-09: they are live, so run them.

WHAT IT DOES
------------
* Discovers `test_*.py` / `*_test.py` via `git ls-files` (committed state, so a
  stray untracked file cannot flap the row), minus scripts/tests/ (its own row)
  and EXCLUDE (already driven by another row).
* Runs each module in its OWN pytest process (several modules share a basename
  such as test_manifest.py, which collides in one process without __init__.py),
  up to JOBS at a time. `-B -p no:cacheprovider` keep it read-only.
* Reconciles failures against scripts/tools_tests.known-failures, the same
  discipline as the repo's KNOWN rows:
    - a failure NOT in the ledger            -> FAIL (regression)
    - a ledgered failure that now PASSES      -> FAIL (stale ledger: delete line)
    - a ledger entry whose module is gone     -> FAIL (stale ledger)
  Ledger lines (`#` comments and blanks ignored):
    FAIL <nodeid-or-module> :: <first line of the failure>
  A module-level entry pins a collection error or a failing script-style test.
* Script-style modules (plain `python file.py` tests; pytest exits 5 with
  nothing collected) are run as `py -3 file.py` and must exit 0.
* Exit 0 = all green; 3 = every failure is pinned (the row renders KNOWN, not
  PASS); 1 = regression or stale ledger.

Pure stdlib. Read-only.
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import functools
import json
import math
import os
from pathlib import Path
import tempfile
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import console_child  # noqa: E402

# Every spawn captures its output, so child_kwargs(redirected=True) adds the
# no-window flag only when this process has no console (no conhost per child).



def isolate_test_env(env=None) -> None:
    """The RUNNER's environment, which every test module child inherits: no test may touch a person's pointer, and tests that spawn a fake
    engine get a private host lease file (scripts/smoke_lib/host_lease.py raises when a test reaches the real lease without this).
    Only the runners' main() calls this. It used to run at import: contracts_cache imports this module in-process for DepIndex, so a
    merge_gate process ran its tier1 with MC2_HOST_LEASE_PATH = a test lease file (12-17 merge-1217-141235/143145/145203: redirected() ->
    no host GPU list -> tier1 'host gate GPU could not be verified (adapter list unreadable)', and gate game rows off the real lease)."""
    env = os.environ if env is None else env
    env["MC2_CURSOR_GUARD_OFF"] = "1"
    env.setdefault("MC2_HOST_LEASE_PATH", os.path.join(tempfile.gettempdir(), f"mc2-host-lease-test-{os.getpid()}.json"))

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LEDGER = os.path.join(ROOT, "scripts", "tools_tests.known-failures")

# Modules driven by a different check-contracts row; running them again here
# would only double the cost.
EXCLUDE = {
    "tests/smoke/test_mod_smoke_staging.py",  # row mod_smoke
    "tools/cxx17_ratchet/test_cxx17_ratchet.py",  # row cxx17_ratchet_selftest
    "tools/vfx_oracle/test_compare_combat_traces.py",  # collected by test_vfx_parity_oracle
    # Assembles release zips and launches a game smoke: needs artifacts + a
    # user-present session, never part of an offline contracts row.
    "scripts/test_release_zip_install.py",
    # A command-line release check (needs --zip-dir and the build box), not a pytest module.
    "scripts/test_linux_clean_install.py",
}

# Test children run under the console python.exe (console_child.python_exe()), never pythonw: the mc2-main-verify task runs
# pyw -> pythonw, and under pythonw every test that spawns sys.executable loses its child's stdout and exit code (main bc4181935
# RED 12-19 01:30: test_console_child, test_deploy_build_layout, test_quiet_output failed only under pythonw).
PY = console_child.python_exe()[0]
PYTEST = [PY, "-B", "-m", "pytest", "-q", "-p", "no:cacheprovider",
          "--tb=short", "-rfEs"]
# box_hygiene: 479 s alone, over 600 s under precheck load; --timeout-s / env override. owner 12-17 12:25: 1.25x the worst completed run is
# under this (the whole tools_tests row completed in 455.9 s, E:/mc2-live/proofs/merge-gate/20261217-021523/gate.log), so it stays.
TIMEOUT_S = int(os.environ.get("MC2_TOOLS_TEST_TIMEOUT_S") or 1200)


ART_PREFIXES = ("tools/blender_pipeline/", "tools/kit/", "tools/mc2data/", "tools/content_pipeline/", "tools/ase_to_glb.py", "tools/asset_cook/", "tools/material_cook/", "tools/mc2texcook/", "tools/mc2x_import/", "release_assets_src/", "mods/", "gameassets/", "data/")


def art_changed(base: str) -> bool:
    result = console_child.run_console(subprocess.run, ["git", "diff", "--name-only", "-z", base, "HEAD"], cwd=ROOT,
                            capture_output=True, text=True, check=True)
    return any(p.startswith(ART_PREFIXES) or p.endswith((".blend", ".glb", ".ktx2", ".png", ".tga", ".fit", ".pak", ".fst"))
               or p.startswith(("scripts/kit", "scripts/run_tools_tests", "scripts/console_child", "scripts/test_audit_site/", "requirements", "pyproject.toml", "pytest.ini", "conftest.py"))
               for p in (line.replace("\\", "/").lower() for line in result.stdout.split("\0")))


def is_art_test(path):
    return path.startswith(("tools/blender_pipeline/"))


# Selection (owner 12-17 "why are we running the full test instead of the relevant ones"): a test module runs when the diff
# touches something it depends on, found by a STATIC scan of the module and, transitively, of the local python it names:
#   * the module itself changed;
#   * a .py in its closure changed (`import x`, `from a.b import c`, relative imports; a name resolves to EVERY tracked file
#     with that module path, so an ambiguous name over-selects, never under-selects; stdlib names are skipped);
#   * a repo file or directory named by a string literal in the closure changed (a script run by path, a fixture, a data dir
#     such as 'data/art/gui'); a bare file name ('dup_check.py') names every tracked file with that name;
#   * a repo file a python module READS by a built path changed: `ROOT / "Gates" / "render_options.h"`,
#     `os.path.join(HERE, "data", "x.json")`, `Path("Gates/render_options.h")` (segments joined), in the test, its helpers AND
#     the shared library code it imports (GUARD scoped-tests path-literal map 12-19: merge-1219-122905 changed
#     Gates/render_options.h; test_render_options_pin reads it through scripts/smoke_lib/render_options_pin.py HEADER, was not
#     selected, and main went red at 76ceb4728c). A bare literal in shared library code (a row input it only names) still is not;
#   * a file under the test's own tool directory changed (tools/<x>/ for tests/<x>/; never the shared test directories);
#   * the explicit row table (scripts/contracts-cache-inputs.txt) maps the module's stem to the changed path.
# Shared fixtures and the runner itself select every test: a changed conftest.py selects every test below its directory and
# RUNNER_PATHS (pytest config, these runners, the result cache) select all. Both full suites run on main every hour
# (orchestration repo, tools/main_red_alarm.py full-board): that run covers what the two rules below leave out (owner 12-21 22:41).
#   * ORCHESTRATION TESTS (scripts/test_ownership.json "orchestration_tests"): the live copy of the tool is in the orchestration repo, which runs
#     these tests on its own board. Here they run for changed python (or a declared input), not for a data file they only name
#     (Gates/gate_table.json alone selected 19 of them).
#   * NOT_PYTHON_INPUTS: a changed file of these types that no test names does not force every test. The build, the unit tests and the game rows
#     check it; 18 merge boards on 12-19..12-21 ran in full for such a file and none found a fault in it.
RUNNER_PATHS = ("pytest.ini", "pyproject.toml", "setup.cfg", "scripts/run_tools_tests.py", "scripts/run_scripts_tests.py",
                "scripts/module_test_cache.py")
NOT_PYTHON_INPUTS = (".cpp", ".h", ".cs", ".pilot", ".pp")
OWNERSHIP_REL = "scripts/test_ownership.json"
_GENERIC_DIRS = {"", "tools", "tests", "scripts", "scripts/tests", "tools/tests", "tools/ops", "tests/unit"}
# Literals naming a native row's inputs are not test dependencies: the unit / saveload / determinism rows own those files and
# python tests name them as fixture strings (tests/unit/CMakeLists.txt in test_lane_merge ran 3 x 70 s modules for any doctest
# edit). The old selector never mapped them either ("ROW INPUTS"); a python test's stem in the row table still maps them.
_NATIVE_ROW_DIRS = {"tests/unit", "tests/saveload/baselines", "tests/smoke/sim_determinism"}
_NATIVE_ROW_PREFIXES = tuple(d + "/" for d in _NATIVE_ROW_DIRS)
_STRING_RE = re.compile(r"""(?:'([^'\n\\]{2,200})'|"([^"\n\\]{2,200})")""")
_IMPORT_RE = re.compile(r"^[ \t]*(?:from[ \t]+(\.*[A-Za-z0-9_.]*)[ \t]+import[ \t]+\(?([A-Za-z0-9_, \t*]+)"
                        r"|import[ \t]+([A-Za-z0-9_., \t]+))", re.M)

_LIT = r"""(?:'[^'\n\\]{1,200}'|"[^"\n\\]{1,200}")"""
# A path built from literal segments: `<expr> / "a" / "b"`, `os.path.join(<expr>, "a", "b")`, `Path(<expr>, "a")`, `Path("a/b")`.
_JOIN_SLASH_RE = re.compile(r"[\w)\]]\s*/\s*(" + _LIT + r"(?:\s*/\s*" + _LIT + r")*)")
_JOIN_CALL_RE = re.compile(r"(?:path\.join|Path|PurePosixPath|PureWindowsPath)\(\s*(?:[\w.()\[\]]+\s*,\s*)*(" + _LIT
                           + r"(?:\s*,\s*" + _LIT + r")*)")
_SEG_RE = re.compile(_LIT)


@functools.lru_cache(maxsize=8192)
def _named_in(text: str) -> tuple[tuple, tuple, tuple]:
    """(imports, string literals, built paths) of one python source, not yet looked up in any tree. A function of the text alone, and the
    slow half of an index: the merge tools and their tests make a new DepIndex of the same files over a hundred times in a process."""
    imports, stdlib = [], getattr(sys, "stdlib_module_names", ())
    for m in _IMPORT_RE.finditer(text):
        if m.group(3):
            names = tuple(x.strip().split(" as ")[0].strip() for x in m.group(3).split(","))
        else:
            base = m.group(1)
            tail = [x.strip().split(" as ")[0].strip() for x in m.group(2).split(",")]
            tail = [t for t in tail if t and t != "*"]
            if base.startswith("."):
                imports.append((base, tuple(tail)))
                continue
            names = (base, *(f"{base}.{t}" for t in tail))
        names = tuple(n for n in names if n and n.split(".")[0] not in stdlib)
        if names:
            imports.append(("", names))
    literals = {(m.group(1) or m.group(2)).strip().replace("\\", "/").removeprefix("./").strip("/") for m in _STRING_RE.finditer(text)}
    joined = {tuple(x.group(0)[1:-1].strip().replace("\\", "/").strip("/") for x in _SEG_RE.finditer(m.group(1)))
              for m in list(_JOIN_SLASH_RE.finditer(text)) + list(_JOIN_CALL_RE.finditer(text))}
    return tuple(imports), tuple(lit for lit in literals if lit and " " not in lit), tuple(joined)


class DepIndex:
    """Static dependency index over the tracked tree (one `git ls-files`; each .py is read at most once)."""

    def __init__(self, root: str, tracked: list[str] | None = None):
        self.root = root
        if tracked is None:
            tracked = console_child.run_console(subprocess.run, ["git", "ls-files", "-z"], cwd=root, capture_output=True,
                                                text=True, encoding="utf-8", errors="replace", check=True).stdout.split("\0")
        self.files = {p.replace("\\", "/") for p in tracked if p}
        self.dirs: set[str] = set()
        self.code_dirs: set[str] = set()
        self.by_name: dict[str, list[str]] = {}
        self.by_mod: dict[str, list[str]] = {}
        for p in self.files:
            parts = p.split("/")
            for i in range(1, len(parts)):
                self.dirs.add("/".join(parts[:i]))
            self.by_name.setdefault(parts[-1], []).append(p)
            if p.endswith(".py"):
                self.code_dirs.add("/".join(parts[:-1]))
                bits = p[:-3].removesuffix("/__init__").split("/")
                for i in range(len(bits)):      # every dotted suffix: a/b/c.py -> 'a.b.c', 'b.c', 'c'
                    self.by_mod.setdefault(".".join(bits[i:]), []).append(p)
        self._direct: dict[str, tuple[frozenset, frozenset]] = {}
        self._closure: dict[str, tuple[frozenset, frozenset]] = {}
        self._reads: dict[str, frozenset] = {}
        self._parsed: dict[str, tuple[tuple, tuple, tuple]] = {}

    def _text(self, rel: str) -> str:
        try:
            with open(os.path.join(self.root, rel), encoding="utf-8", errors="replace") as f:
                return f.read()
        except OSError:
            return ""

    def _named(self, rel: str) -> tuple[tuple, tuple, tuple]:
        if rel not in self._parsed:
            self._parsed[rel] = _named_in(self._text(rel))
        return self._parsed[rel]

    def direct(self, rel: str) -> tuple[frozenset, frozenset, frozenset]:
        """(imports, files, dirs) one .py names directly: its resolved local imports, and the repo files / directories its
        string literals name."""
        hit = self._direct.get(rel)
        if hit is not None:
            return hit
        here = rel.rsplit("/", 1)[0] if "/" in rel else ""
        imports, files, dirs = set(), set(), set()
        named, literals, _ = self._named(rel)
        for base, names in named:
            if base:        # a relative import
                up = len(base) - len(base.lstrip("."))
                anchor = here.split("/") if here else []
                anchor = anchor[:max(0, len(anchor) - (up - 1))]
                rest = base.lstrip(".")
                for name in ([rest] if rest else []) + [f"{rest}.{t}" if rest else t for t in names]:
                    cand = "/".join(anchor + name.split("."))
                    imports.update(c for c in (cand + ".py", cand + "/__init__.py") if c in self.files)
                continue
            for name in names:
                bits = name.split(".")
                for i in range(len(bits), 0, -1):       # a.b.c, then the packages a.b and a
                    imports.update(self.by_mod.get(".".join(bits[:i]), ()))
        for lit in literals:
            if lit in _NATIVE_ROW_DIRS or lit.startswith(_NATIVE_ROW_PREFIXES):
                continue
            if lit in self.files:
                files.add(lit)
            elif "/" in lit and lit in self.dirs and lit not in self.code_dirs:
                dirs.add(lit)       # a data directory (a code directory named in a literal is a sys.path entry: imports cover it)
            elif "/" not in lit and "." in lit:
                files.update(p for p in self.by_name.get(lit, ()) if not p.startswith(_NATIVE_ROW_PREFIXES))
        imports.discard(rel)
        files.discard(rel)
        hit = (frozenset(imports), frozenset(files), frozenset(dirs))
        self._direct[rel] = hit
        return hit

    def reads(self, rel: str) -> frozenset:
        """The repo files `rel` reads by a BUILT path: literal segments joined by `/` or path.join/Path (see the selection notes)."""
        hit = self._reads.get(rel)
        if hit is not None:
            return hit
        found = set()
        for segs in self._named(rel)[2]:
            for i in range(len(segs)):          # every suffix: ROOT / "Gates" / "x.h" and HERE / ".." / "Gates" / "x.h"
                lit = "/".join(s for s in segs[i:] if s and s != ".")
                if lit in self.files and not lit.startswith(_NATIVE_ROW_PREFIXES) and lit != rel:
                    found.add(lit)
                    break
        hit = frozenset(found)
        self._reads[rel] = hit
        return hit

    def imports(self, roots) -> set[str]:
        """`roots` plus every local module they import, transitively."""
        seen, todo = set(roots), list(roots)
        while todo:
            for p in self.direct(todo.pop())[0]:
                if p not in seen:
                    seen.add(p)
                    todo.append(p)
        return seen

    def closure(self, rel: str) -> tuple[frozenset, frozenset]:
        """(files, dirs) test module `rel` depends on: its import closure; the files and directories named by string literals
        in it and in the helpers it imports from its own directory (literals in shared library code are that code's business,
        not the test's); and the import closure of every python script it names (a script it runs by path)."""
        hit = self._closure.get(rel)
        if hit is not None:
            return hit
        here = rel.rsplit("/", 1)[0] if "/" in rel else ""
        code = self.imports([rel])
        files, dirs = set(code), set()
        for p in [rel] + [c for c in code if (c.rsplit("/", 1)[0] if "/" in c else "") == here]:
            _, f, d = self.direct(p)
            files |= f
            dirs |= d
        own = [rel] + [c for c in code if (c.rsplit("/", 1)[0] if "/" in c else "") == here]
        for p in set(own) | {i for o in own for i in self.direct(o)[0]}:
            files |= self.reads(p)          # files read by a built path: by the test, its helpers and the modules THEY import directly
        files |= self.imports([p for p in files if p.endswith(".py")])
        hit = (frozenset(files), frozenset(dirs))
        self._closure[rel] = hit
        return hit


def _tool_dirs(mod: str) -> list[str]:
    """The directories a test module's own tool lives in: its directory (minus a trailing /tests) and, for tests/<x>/, tools/<x>/.
    None for the shared test directories (tools/, tools/tests/, tools/ops/, scripts/tests/ hold tests of unrelated tools)."""
    parent = mod.rsplit("/", 1)[0] if "/" in mod else ""
    if parent.endswith("/tests"):
        parent = parent[:-6]
    dirs = [parent] + (["tools/" + parent[6:]] if parent.startswith("tests/") else [])
    return [d for d in dirs if d not in _GENERIC_DIRS]


def orchestration_tests() -> list[str]:
    with open(os.path.join(ROOT, OWNERSHIP_REL), encoding="utf-8") as f:
        return json.load(f).get("orchestration_tests", [])


def orchestration_problems(listed) -> list[str]:
    """Why this list of orchestration tests must be refused: a line for a test that is gone (deleted, renamed) or listed twice."""
    return [f"stale orchestration_tests line: {m} (no such test; delete the line)" for m in listed
            if not (re.search(r"(^|/)(test_[^/]*|[^/]*_test)\.py$", m) and os.path.isfile(os.path.join(ROOT, m)))] \
        + [f"duplicate orchestration_tests line: {m}" for m in sorted({m for m in listed if listed.count(m) > 1})]


def select_tests(mods, paths, index: "DepIndex | None" = None, declarations=None, orchestration=None):
    """-> (the modules of `mods` the diff reaches, in input order; {changed path: a module that covers it}).
    `orchestration` = the tests that python changes and declared inputs select, data files do not (default: the repo's list)."""
    import contracts_cache as cc
    paths = [p.replace("\\", "/") for p in paths if p]
    if not paths or not mods:
        return [], {}
    if any(p in RUNNER_PATHS or p.startswith("scripts/test_audit_site/") for p in paths):
        return list(mods), {p: "runner" for p in paths}
    index = index or DepIndex(ROOT)
    declarations = cc.load_decls(ROOT) if declarations is None else declarations
    orchestration = frozenset(orchestration_tests() if orchestration is None else orchestration)
    conftest_dirs = [p.rsplit("/", 1)[0] if "/" in p else "" for p in paths if p.rsplit("/", 1)[-1] == "conftest.py"]
    changed = set(paths)
    selected, covered = [], {}
    for mod in mods:
        # A test that is changed itself still covers the files it reads. Until 12-22 it covered only itself, so a data file changed together with all
        # of its tests read as UNMAPPED and forced every module (scripts/build_inputs.txt: 787 s and 572 s of contracts in two windows).
        hits = [mod] if mod in changed else []
        if any(d == "" or mod.startswith(d + "/") for d in conftest_dirs):
            hits += [p for p in paths if p.rsplit("/", 1)[-1] == "conftest.py"]
        files, dirs = index.closure(mod)
        if mod in orchestration:
            files, dirs = {f for f in files if f.endswith(".py")}, ()
        hits += [p for p in paths if p in files or any(p.startswith(d + "/") for d in dirs)]
        hits += [p for p in paths if p.startswith(tuple(d + "/" for d in _tool_dirs(mod)))]
        stem = mod.rsplit("/", 1)[-1].removeprefix("test_").removesuffix("_test.py").removesuffix(".py")
        specs = [s for s in declarations.get(stem, []) if s != "." and not s.startswith(("!", "+"))]
        hits += [p for p in paths if any(cc._match(p, s) for s in specs)]
        for p in hits:
            covered.setdefault(p, mod)
        if hits:
            selected.append(mod)
    return selected, covered


def scoped_modules(mods, paths, index: "DepIndex | None" = None):
    """The modules of `mods` the diff `paths` reaches (select_tests). An unmapped changed path returns every module, unless its type is in
    NOT_PYTHON_INPUTS; a path mapped to the other aggregate's tests, or named only by orchestration tests, is still mapped."""
    paths = [p.replace("\\", "/") for p in paths if p]
    row_inputs = ("tests/unit/", "tests/saveload/baselines/", "tests/smoke/sim_determinism/")
    selected, _ = select_tests(mods, paths, index)
    if not selected and mods and all(is_art_test(m) for m in mods) and any(p.startswith(ART_PREFIXES) for p in paths):
        return mods
    owned = [p for p in paths if p.startswith(row_inputs) or "allowlist" in p]
    if owned:
        print("ROW INPUTS (native/baseline/allowlist): " + ", ".join(owned))
    rest = [p for p in paths if p not in owned and not p.startswith(("docs/", ".claude/")) and not p.endswith((".md", ".rst"))]
    if rest:
        everyone = sorted(set(discover("all")) | {"scripts/tests/" + n for n in os.listdir(os.path.join(ROOT, "scripts/tests"))
                                                  if n.startswith("test_") and n.endswith(".py")})
        index = index or DepIndex(ROOT)
        run_here = select_tests(everyone, rest, index)[1]
        covered = select_tests(everyone, rest, index, orchestration=())[1]
        named_there = [p for p in rest if p in covered and p not in run_here]
        if named_there:
            print("ORCHESTRATION TESTS ONLY (no other test names these; the hourly full board on main runs those tests): " + ", ".join(named_there))
        unmapped = [p for p in rest if p not in covered]
        left = [p for p in unmapped if p.lower().endswith(NOT_PYTHON_INPUTS)]
        if left:
            print("NO PYTHON TEST (left to the build, the unit tests, the game rows and the hourly full board on main): " + ", ".join(left))
        unmapped = [p for p in unmapped if p not in left]
        if unmapped:
            # The nightly gate is retired (owner 12-17 21:03) and an hour is long for a tooling fault: such a file forces the full set.
            print("UNMAPPED -> FULL (no nightly; these files forced every module): " + ", ".join(unmapped))
            return list(mods)
    return selected


def discover(suite="all") -> list[str]:
    out = console_child.run_console(subprocess.run,
        ["git", "ls-files", "*test_*.py", "*_test.py"],
        cwd=ROOT, capture_output=True, text=True, check=True).stdout
    mods = []
    for p in out.splitlines():
        base = os.path.basename(p)
        if not (base.startswith("test_") or base.endswith("_test.py")):
            continue
        if p.startswith(("scripts/tests/", "3rdparty/")) or p in EXCLUDE:  # 3rdparty: vendored upstream tests (crashpad), not ours
            continue
        if not os.path.isfile(os.path.join(ROOT, p)):
            continue  # deleted in the working tree, not yet committed
        is_art = is_art_test(p)
        if suite == "all" or is_art == (suite == "art"):
            mods.append(p)
    return sorted(mods)


def load_ledger() -> dict[str, str]:
    fails: dict[str, str] = {}
    if not os.path.isfile(LEDGER):
        return fails
    with open(LEDGER, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            m = re.match(r"FAIL (\S+) :: (.+)$", line)
            if not m:
                raise SystemExit(f"{LEDGER}:{n}: malformed ledger line: {line!r}")
            fails[m.group(1)] = m.group(2)
    return fails


# Long-pole split (gate speed 12-17): the contracts row's wall was one module's wall (test_merge_speedups 250 s, test_lane_merge
# 139 s, test_control_map_tool 129 s under merge load) while the other workers sat idle. A module whose last recorded run took
# SPLIT_SECS or more runs its tests across pytest-xdist workers, one per SPLIT_SECS of its cost and at most SPLIT_WORKERS, and the
# slowest modules start first. So a module of a minute takes two workers and one of four minutes eight. 30 s each on a normal PC leaves room for a loaded one.
SPLIT_SECS = float(os.environ.get("MC2_TEST_SPLIT_SECS") or 30)
SPLIT_WORKERS = int(os.environ.get("MC2_TEST_SPLIT_WORKERS") or 8)   # the most; 0 = never split


def xdist_available() -> bool:
    import importlib.util
    return importlib.util.find_spec("xdist") is not None


def split_workers(secs: float, available: bool) -> int:
    """xdist workers for a module that costs `secs` in one process (0 = run it in one process)."""
    return min(SPLIT_WORKERS, max(2, math.ceil(secs / SPLIT_SECS))) if available and SPLIT_WORKERS > 1 and secs >= SPLIT_SECS else 0


def recorded_runs(cache, tier: str) -> dict:
    """{module: its last used result, with the run time}. A disabled cache (--no-cache, nightly) still reads the shared store
    for timings only: it never decides a hit."""
    import module_test_cache as mtc
    try:
        return mtc.newest_runs(ROOT, tier)
    except subprocess.CalledProcessError:
        return {}


# Board share (merge speed 12-17): inside the parallel contracts board every row starts with MC2_TEST_JOBS=1, so a pytest row ran its
# modules one at a time for the whole tail of the board (sentinel merge-1217-115639: scripts_tests 293 modules in 1130 s, the module
# times summing to ~1070 s, while the board's other slots sat idle). check-contracts.sh names its slot directory (MC2_BOARD_DIR:
# <i>.run = a row's label while it runs, <i>.rc once it is done) and its row budget (MC2_BOARD_JOBS = -j, the JOBS core budget); a
# pytest row then takes the slots the other rows are not using, split evenly between the pytest rows still running. The total
# stays at the board's -j: the share only hands idle slots to the long poles.
PYTEST_ROWS = frozenset({"scripts_tests", "tools_tests"})


def board_share(jobs: int, board_dir: str | None = None, board_jobs: str | int | None = None) -> int:
    """Modules this pytest row may run at once: `jobs` outside the board, else its share of the board's idle slots (>= jobs)."""
    board_dir = os.environ.get("MC2_BOARD_DIR", "") if board_dir is None else board_dir
    try:
        total = int(os.environ.get("MC2_BOARD_JOBS", "") if board_jobs is None else board_jobs)
    except ValueError:
        total = 0
    if not board_dir or total <= jobs:
        return jobs
    others = pytest = 0
    try:
        names = os.listdir(board_dir)
    except OSError:
        return jobs
    done = {n[:-3] for n in names if n.endswith(".rc")}
    for n in names:
        if not n.endswith(".run") or n[:-4] in done:
            continue
        try:
            with open(os.path.join(board_dir, n), encoding="utf-8", errors="replace") as f:
                label = f.read().strip()
        except OSError:
            continue
        if label in PYTEST_ROWS:
            pytest += 1
        elif label == "vk_shaders_compile":
            others += int(os.environ.get("MC2_SHADER_JOBS", "1"))
        else:
            others += 1
    return max(jobs, (total - others) // max(1, pytest))


def longest_first(mods: list[str], prior: dict) -> list[str]:
    """Submission order: longest last-recorded run first (unknown = 0), ties in module order."""
    return sorted(mods, key=lambda m: -prior.get(m, 0))


def run_module(mod: str, env=None, workers: int = 0) -> tuple[str, int, list[str], str]:
    """Run one module; retry ONCE when it failed without naming a test.

    A non-zero exit with no FAILED/ERROR node id (except a timeout) is an infrastructure hiccup
    (measured: a transient WinError 2 during collection while ~16 contract rows
    ran in parallel), not a test verdict. A real test failure is deterministic
    and is never retried.

    workers > 1 runs the module under pytest-xdist. A red split run (other than a timeout) is re-run in one process and that
    run is the verdict (the pre-split behaviour), so a module that is not xdist-safe costs time, never a false red or green.
    """
    if workers > 1:
        res = _run_module_once(mod, env, workers)
        if res[1] in (0, 124):
            return res
        print(f"[run_tests] {mod}: split run red (rc={res[1]}); verdict from a one-process re-run", flush=True)
    res = _run_module_once(mod, env)
    if res[1] not in (0, 124) and not res[2]:
        res = _run_module_once(mod, env)
    return res


def _run_module_once(mod: str, env=None, workers: int = 0) -> tuple[str, int, list[str], str]:
    """Return (module, rc, failed node ids, tail of output)."""
    try:
        p = subprocess.run(PYTEST + (["-n", str(workers)] if workers > 1 else []) + [mod], cwd=ROOT, capture_output=True,
                           text=True, encoding="utf-8", errors="replace", timeout=TIMEOUT_S, env=env,
                           **console_child.child_kwargs(redirected=True))
        text, rc = (p.stdout or "") + (p.stderr or ""), p.returncode
        if rc == 5 and re.search(r"\b[1-9]\d* skipped\b", text):
            rc = 0  # module-level pytest.skip: no collected tests, not a script
        if rc == 5:  # nothing collected: script-style test, run it directly
            p = subprocess.run([PY, "-B", mod], cwd=ROOT,
                               capture_output=True, text=True, encoding="utf-8", errors="replace",
                               timeout=TIMEOUT_S, env=env,
                               **console_child.child_kwargs(redirected=True))
            text, rc = (p.stdout or "") + (p.stderr or ""), p.returncode
            if rc != 0:  # report as a module-level failure
                text += f"\nFAILED {mod} - script exited {rc}"
    except subprocess.TimeoutExpired:
        return mod, 124, [], f"timed out after {TIMEOUT_S}s"
    failed = []
    for line in text.splitlines():
        m = re.match(r"(?:FAILED|ERROR) (\S+)", line)
        if m:
            failed.append(m.group(1))
    return mod, rc, failed, "\n".join(text.splitlines()[-8:])


def run_all(mods: list[str], jobs: int, tier: str, no_cache: bool = False, report: bool = False):
    """Run every module (own process each, `jobs` at a time) through the per-module result cache
    (scripts/module_test_cache.py): a module whose recorded inputs are unchanged and that fully passed last time is
    not run. Returns [(module, rc, failed ids, tail)] in module order."""
    import time
    import module_test_cache as mtc
    cache = mtc.ModuleTestCache(ROOT, tier, enabled=not no_cache)
    if cache.enabled:
        cache.tree_key()          # computed once, before anything runs: the pre-run state of the tree
    infos: dict[str, dict] = {}

    runs = recorded_runs(cache, tier)
    # What a module costs in one process. Its last time alone made a module of 40 to 160 s split only every second run.
    prior = {m: float((runs.get(m) or {}).get("secs") or 0) * int((runs.get(m) or {}).get("workers") or 1) for m in mods}
    can_split = xdist_available()

    def one(mod):
        def run(env):
            env = dict(env)
            env.pop("MC2_GATE_BASE", None)  # selection belongs to this runner, not pytest's fixture repositories
            env.pop("MC2_BOARD_DIR", None)  # so does the board's slot map: a test that runs a board or a runner gets its own
            env.pop("MC2_BOARD_JOBS", None)
            env.pop("MC2_SHADER_JOBS", None)
            w = split_workers(prior[mod], can_split)
            cache.workers[mod] = max(1, w)
            res = run_module(mod, env, workers=w) if w else run_module(mod, env)
            return res[1], res[3], res
        res, hit, info = mtc.run_with_cache(cache, mod, "pytest:" + mod, run)
        if hit:
            return (mod, 0, [], "")
        infos[mod] = info
        # check-contracts.sh hands this line on at the end of its log: tools/ops/slow_checks.py names the slow file, not only the row
        print(f"[run_tests] module {mod} rc={res[1]} secs={info.get('secs', 0):.0f} workers={cache.workers.get(mod, 1)}", flush=True)
        return res

    board_jobs = os.environ.get("MC2_BOARD_JOBS", "")
    cap = max(jobs, int(board_jobs) if board_jobs.isdigit() else 0)
    futs: dict = {}
    widest = 0
    with cf.ThreadPoolExecutor(max_workers=max(1, cap)) as ex:
        # longest recorded run first (LPT), so a long pole never starts last; results stay in module order. Modules are handed
        # out as slots free up, at most board_share() at once (re-read on every completion and every 2 s).
        queue = longest_first(mods, prior)
        running: set = set()
        while queue or running:
            share = board_share(jobs)
            while queue and len(running) < share:
                m = queue.pop(0)
                futs[m] = ex.submit(one, m)
                running.add(futs[m])
            widest = max(widest, len(running))
            _, running = cf.wait(running, timeout=2.0, return_when=cf.FIRST_COMPLETED)
        results = [futs[m].result() for m in mods]
    if widest > jobs:
        print(f"[run_tests] board share: up to {widest} modules at once (row floor {jobs}, board -j{board_jobs})")
    if report or os.environ.get("MC2_TEST_CACHE_REPORT") == "1":
        print(f"[test-cache:{tier}] {cache.stats['hit']} hit, {cache.stats['ran']} ran, "
              f"{cache.stats['uncacheable']} without a record")
        rows = sorted(((i or {}).get("secs", 0), m, i or {}) for m, i in infos.items())
        for secs, m, i in reversed(rows):
            ks = i.get("kinds") or {}
            print(f"[test-cache:{tier}] ran {secs:6.1f}s {m}: {cache.miss.get(m, '?')}")
            if i.get("tree"):
                print(f"[test-cache:{tier}] WHOLE-TREE {secs:6.1f}s {m}: {'; '.join(i.get('opaque', [])[:2])}")
            elif set(ks) - {"foreign", "harmless"}:
                print(f"[test-cache:{tier}] scoped     {secs:6.1f}s {m}: {ks}")
    return results


def default_jobs():
    try:
        return max(1, int(Path("A:/Games/mc2-ops/JOBS").read_text().strip()))
    except (OSError, ValueError):
        return min(6, os.cpu_count() or 2)


def main() -> int:
    isolate_test_env()
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    ap.add_argument("--jobs", type=int,
                    default=int(os.environ.get("MC2_TEST_JOBS", "") or default_jobs()))
    ap.add_argument("--list", action="store_true", help="print modules and exit")
    ap.add_argument("--timeout-s", type=int, help="per-module timeout (default 1200, or MC2_TOOLS_TEST_TIMEOUT_S)")
    ap.add_argument("--suite", choices=("tools", "art", "all"), default="tools")
    ap.add_argument("--base", default=os.environ.get("MC2_GATE_BASE"), help="run only tests mapped to this committed diff; omitted = nightly/full suite")
    ap.add_argument("--no-cache", action="store_true", help="run every module (also CONTRACTS_NO_CACHE=1)")
    ap.add_argument("--report", action="store_true", help="print cache hits and the opaque (whole-tree) modules")
    args = ap.parse_args()
    if args.timeout_s:
        global TIMEOUT_S
        TIMEOUT_S = args.timeout_s

    stale = orchestration_problems(orchestration_tests())
    if stale:
        print("\n".join(f"FAIL: ownership: {OWNERSHIP_REL}: {x}" for x in stale))
        return 1
    mods = discover(args.suite)
    if args.base:
        paths = console_child.run_console(subprocess.check_output, ["git", "diff", "--name-only", "-z", args.base, "HEAD"], cwd=ROOT, text=True).split("\0")
        mods = scoped_modules(mods, paths)
    if args.list:
        print("\n".join(mods))
        return 0
    if not mods:
        print("tools_tests: no modules mapped to the diff; the full suite runs hourly on main")
        return 0 if args.base else 1

    led_fail = {node: reason for node, reason in load_ledger().items()
                if (not args.base or node.split("::")[0] in mods)
                and (args.suite == "all" or is_art_test(node.split("::")[0]) == (args.suite == "art"))}
    bad: list[str] = []
    seen_fail: set[str] = set()
    passed = 0
    skipped = 0

    for mod, rc, failed, tail in run_all(mods, args.jobs, "tools-" + args.suite, args.no_cache, args.report):
        if rc == 0:
            if re.search(r"\b[1-9]\d* skipped\b", tail) and not re.search(r"\b[1-9]\d* passed\b", tail):
                print(f"tools_tests: SKIP in {mod}\n{tail}")
                skipped += 1
            else:
                passed += 1
            continue
        if not failed:  # timeout / crash / interrupted with no FAILED line
            bad.append(f"{mod}: pytest rc={rc} with no FAILED/ERROR lines\n{tail}")
            continue
        for node in failed:
            if node in led_fail:
                seen_fail.add(node)
            else:
                bad.append(f"{node}: NEW failure (not in the ledger)\n{tail}")

    all_mods = set(mods)
    for node in led_fail:
        if node not in seen_fail:
            mod = node.split("::")[0]
            why = ("module no longer exists" if mod not in all_mods
                   else "now passes")
            bad.append(f"ledger entry stale ({why}): FAIL {node}")

    for b in bad:
        print("VIOLATION:", b)
    if bad:
        return 1
    print(f"tools_tests: {len(mods)} modules, {passed} fully green, {skipped} skipped, "
          f"{len(seen_fail)} failing node(s) pinned in the ledger")
    if seen_fail:
        for n in sorted(seen_fail):
            print(f"KNOWN: {n} -- {led_fail[n]}")
        return 3
    return 0


if __name__ == "__main__":
    sys.exit(main())
