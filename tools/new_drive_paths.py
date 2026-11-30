#!/usr/bin/env python3
"""Lane precheck: a diff must not ADD a hardcoded drive-letter path (A:/ E:/ G:/) in scripts/ or tools/ Python code.

The farm laptop gate has no E: drive (W138d: a hardcoded E:\\ path passed `lane_merge --lint` and failed on merged HEAD).
Hard fail (not a warning): only paths ADDED by the diff count, so existing ones never fire, and the escapes are cheap:
  * read the path from an env var with the drive path as the default (`os.environ.get("X", "E:/...")`) -- exempt;
  * a docstring, comment or test file -- not checked (message strings that merely mention a path need the marker);
  * `# drive-path: ok <why>` on the line;
  * PC/box-only lane tooling in ALLOW_PREFIXES below.

  py -3 tools/new_drive_paths.py --base <ref> --head <ref>     exit 0 ok, 1 hardcoded drive paths added

Ratchet over the whole tree (the diff above only sees one lane's diff):
  py -3 tools/new_drive_paths.py --check               exit 0 ok, 1 a file holds more drive paths than the baseline
  py -3 tools/new_drive_paths.py --write-baseline      (re)write new_drive_paths_baseline.json from the tree

Every string constant with ANY drive letter ([A-Z]: followed by a slash or a backslash) counts, over the diff's scope
plus the tests/ tree: test files stay out, as in the diff. A file may not hold more than the baseline records and a file
the baseline does not know may hold none; a drop is fine (lower the baseline with --write-baseline).
scripts/paths.py is where the project roots live.
"""
from __future__ import annotations

import argparse
import ast
import json
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import console_child  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
DRIVE = re.compile(r"(?<![A-Za-z0-9])[AEG]:[/\\]")
RATCHET_DRIVE = re.compile(r"(?<![A-Za-z0-9])[A-Z]:[/\\]")
MARKER = "drive-path: ok"
HUNK = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))?")
BASELINE = Path(__file__).resolve().with_name("new_drive_paths_baseline.json")
RATCHET_SKIP = ("__pycache__", "3rdparty", "node_modules")
# PC/box-only lane tooling (never runs on the laptop gate) and config files that exist to name the machine's drives.
ALLOW_PREFIXES = ("tools/lane_", "tools/box_", "tools/farm/host.py", "scripts/tests/", "tools/tests/", "tools/test_")


def git(*args: str) -> str:
    r = subprocess.run(["git", *args], capture_output=True, text=True, encoding="utf-8", errors="replace",
                       **console_child.child_kwargs(redirected=True))
    if r.returncode != 0:
        raise RuntimeError(f"git {' '.join(args[:2])} failed rc={r.returncode}: {r.stderr.strip()[:200]}")
    return r.stdout


def checked(path: str) -> bool:
    name = path.rsplit("/", 1)[-1]
    return (path.endswith(".py") and path.startswith(("scripts/", "tools/")) and not path.startswith(ALLOW_PREFIXES)
            and not name.startswith("test_"))


def ratchet_checked(path: str) -> bool:
    return checked(path) or (path.endswith(".py") and path.startswith("tests/") and not path.rsplit("/", 1)[-1].startswith("test_"))


def added_lines(diff: str) -> dict[str, set[int]]:
    """{path: new-file line numbers added} from a `git diff -U0` text."""
    out: dict[str, set[int]] = {}
    path, line = None, 0
    for raw in diff.splitlines():
        if raw.startswith("+++ "):
            path = raw[6:] if raw.startswith("+++ b/") else None
        elif (m := HUNK.match(raw)):
            line = int(m.group(1))
        elif path and raw.startswith("+") and not raw.startswith("+++"):
            out.setdefault(path, set()).add(line)
            line += 1
    return out


def drive_strings(source: str, lines: set[int], drive: re.Pattern = DRIVE) -> list[tuple[int, str]]:
    """(line, text) of non-docstring string constants on `lines` holding a drive path, minus env-var defaults and marked lines."""
    try:
        tree = ast.parse(source)
    except SyntaxError:
        return []
    src = source.splitlines()
    skip: set[int] = set()   # id() of constants that are docstrings / expression statements, or an env lookup's default
    for node in ast.walk(tree):
        if isinstance(node, ast.Expr) and isinstance(node.value, ast.Constant):
            skip.add(id(node.value))
        if isinstance(node, ast.Call) and getattr(node.func, "attr", getattr(node.func, "id", "")) in ("get", "getenv"):
            skip.update(id(a) for a in node.args[1:] if isinstance(a, ast.Constant))
    bad = []
    for node in ast.walk(tree):
        if isinstance(node, ast.Constant) and isinstance(node.value, str) and id(node) not in skip and drive.search(node.value):
            if node.lineno in lines and MARKER not in src[node.lineno - 1]:
                bad.append((node.lineno, node.value.strip().splitlines()[0][:80]))
    return sorted(set(bad))


def check(base: str, head: str) -> list[str]:
    diff = git("diff", "-U0", "--no-color", f"{base}...{head}", "--", "scripts", "tools")
    problems = []
    for path, lines in sorted(added_lines(diff).items()):
        if not checked(path):
            continue
        for lineno, text in drive_strings(git("show", f"{head}:{path}"), lines):
            problems.append(f"{path}:{lineno}: hardcoded drive path {text!r}")
    return problems


def ratchet_sites(root: Path) -> dict[str, list[int]]:
    """{path: line numbers} of the drive-path string constants a ratchet may not grow, with the same escapes as the diff."""
    out: dict[str, list[int]] = {}
    for d in ("scripts", "tools", "tests"):
        for p in sorted((root / d).rglob("*.py")):
            rel = p.relative_to(root).as_posix()
            if any(part in RATCHET_SKIP for part in p.parts) or not ratchet_checked(rel):
                continue
            try:
                src = p.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            sites = [ln for ln, _ in drive_strings(src, set(range(1, len(src.splitlines()) + 1)), RATCHET_DRIVE)]
            if sites:
                out[rel] = sites
    return out


def check_ratchet(root: Path, baseline: Path = BASELINE) -> list[str]:
    """Files holding more drive paths than the baseline records (a file the baseline does not know may hold none)."""
    known = json.loads(baseline.read_text(encoding="utf-8")) if baseline.is_file() else {}
    problems = []
    for path, sites in sorted(ratchet_sites(root).items()):
        allowed = known.get(path, 0)
        if len(sites) > allowed:
            shown = ", ".join(map(str, sites[:8])) + ("..." if len(sites) > 8 else "")
            problems.append(f"{path}: {len(sites)} hardcoded drive path(s), baseline allows {allowed} (lines {shown})")
    return problems


def write_baseline(root: Path, baseline: Path = BASELINE) -> int:
    counts = {path: len(sites) for path, sites in sorted(ratchet_sites(root).items())}
    baseline.write_text(json.dumps(counts, indent=1) + "\n", encoding="utf-8", newline="\n")
    return len(counts)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--base", help="diff precheck: base ref")
    ap.add_argument("--head", help="diff precheck: head ref")
    ap.add_argument("--check", action="store_true", help="ratchet: no file holds more drive paths than the baseline")
    ap.add_argument("--write-baseline", action="store_true", help="ratchet: (re)write the baseline from the tree")
    a = ap.parse_args(argv)
    if a.check or a.write_baseline:
        if a.write_baseline:
            print(f"new_drive_paths: baseline written ({write_baseline(ROOT)} files)")
            return 0
        try:
            bad = check_ratchet(ROOT)
        except (OSError, ValueError) as exc:
            print(f"new_drive_paths: FAIL (cannot read the baseline: {exc})")
            return 1
        for b in bad:
            print("NEW DRIVE PATH " + b + f" (read a root from scripts/paths.py, or add `# {MARKER} <why>`)")
        print(f"new_drive_paths: {'FAIL ' + str(len(bad)) if bad else 'PASS'} ratchet")
        return 1 if bad else 0
    if not (a.base and a.head):
        ap.error("--base and --head (diff precheck), or --check / --write-baseline (ratchet)")
    try:
        bad = check(a.base, a.head)
    except RuntimeError as exc:
        print(f"new_drive_paths: FAIL (cannot read the diff: {exc})")
        return 1
    for b in bad:
        print("NEW DRIVE PATH " + b + " (the laptop gate has no E: drive: read it from an env var default, or add `# " + MARKER + " <why>`)")
    print(f"new_drive_paths: {'FAIL ' + str(len(bad)) if bad else 'PASS'}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
