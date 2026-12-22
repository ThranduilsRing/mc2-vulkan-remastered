"""No bare subprocess console spawns in repo tooling (owner 12-12: console windows must not flash on the desktop).

Every subprocess.Popen/run/call/check_output/check_call in scripts/ and tools/ (and the ops repo when present) must pass
console_child.child_kwargs() (or `**kw`, creationflags, startupinfo, or go through proc.run / console_child.run_console).
Also: unit tests must not bind all interfaces (Windows Firewall prompt for every new exe path).
"""
import ast
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OPS = Path("A:/Games/mc2-ops")
FN = {"Popen", "run", "call", "check_output", "check_call"}
# scripts/launch: the owner's interactive launchers (deployed beside mc2.exe; they keep his console, import-campaign prompts on it).
SKIP = {"launch", "_retired", "archive", "reviews", "dist", "3rdparty", "__pycache__", "tests", ".git", "build64", "node_modules"}


def _bare(path):
    src = path.read_text(encoding="utf-8", errors="replace")
    try:
        tree = ast.parse(src)
    except SyntaxError:
        return []
    bad = []
    for n in ast.walk(tree):
        f = getattr(n, "func", None)
        if not (isinstance(n, ast.Call) and isinstance(f, ast.Attribute) and isinstance(f.value, ast.Name)
                and f.value.id == "subprocess" and f.attr in FN):
            continue
        seg = ast.get_source_segment(src, n) or ""
        if (any(k.arg is None or k.arg in ("creationflags", "startupinfo") for k in n.keywords)
                or "child_kwargs" in seg or "_cc_kw" in seg):
            continue
        bad.append(f"{path}:{n.lineno}")
    return bad


def _scan(base):
    out = []
    for p in base.rglob("*.py"):
        if SKIP & set(p.relative_to(base).parts) or p.name.startswith("test_") or p.name.startswith("backup"):
            continue
        if "backup-" in str(p) or p.name == "console_child.py":
            continue
        out += _bare(p)
    return out


def test_repo_tooling_has_no_bare_console_spawns():
    bad = _scan(ROOT / "scripts") + _scan(ROOT / "tools")
    assert not bad, "bare subprocess spawn (use console_child.child_kwargs()):\n" + "\n".join(bad)


def test_ops_tooling_has_no_bare_console_spawns():
    import pytest
    if not OPS.is_dir():
        pytest.skip("ops repo not present")
    bad = [b for p in OPS.glob("*.py") if not p.name.startswith("test_") for b in _bare(p)] + [b for d in ("hooks", "stallwatch", "tools") if (OPS / d).is_dir() for b in _scan(OPS / d)]
    assert not bad, "bare subprocess spawn in ops tooling:\n" + "\n".join(bad)


def test_unit_tests_do_not_bind_all_interfaces():
    offenders = []
    for p in (ROOT / "tests" / "unit").glob("*.cpp"):
        for i, line in enumerate(p.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            if re.search(r'\.open\(\s*true\s*,\s*("0\.0\.0\.0|net::allInterfacesEndpoint)|INADDR_ANY', line):
                offenders.append(f"{p.name}:{i}")
    assert not offenders, "unit tests must listen on 127.0.0.1 only (firewall prompt): " + ", ".join(offenders)
