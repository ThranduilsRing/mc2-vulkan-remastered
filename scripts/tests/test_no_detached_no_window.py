"""Lint: no creationflags under tools/ or scripts/ combine DETACHED_PROCESS (0x8) with CREATE_NO_WINDOW (0x08000000).

12-17 11:00-11:20: tools/ops/farm_feeder.py launched its mac-start child with DETACHED_PROCESS | CREATE_NO_WINDOW. DETACHED_PROCESS voids
CREATE_NO_WINDOW, so py.exe's python.exe child allocated a fresh VISIBLE console on every watchdog pass: ~17 python windows stacked on the
owner's desktop (fixed 0c8efb48e1 for that file only; tools/ops/dispatch.py NT_FLAGS had the same combination). Background children use
console_child.child_kwargs() or CREATE_NO_WINDOW (+ CREATE_NEW_PROCESS_GROUP) without DETACHED_PROCESS.

Checked expressions: every `creationflags=` argument, every value assigned to a name containing FLAG, and every `|` chain that spells
DETACHED_PROCESS or CREATE_NO_WINDOW by name. Each is folded to its flag bits (module-level int constants resolved by name); one that holds
both bits is a hit.
"""
import ast
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DETACHED, NO_WINDOW = 0x00000008, 0x08000000
NAMED = {"DETACHED_PROCESS": DETACHED, "CREATE_NO_WINDOW": NO_WINDOW}


def _bits(node, consts=None):
    """Flag bits of an int expression: literals, DETACHED_PROCESS / CREATE_NO_WINDOW (names or attributes), module int constants, `|` chains."""
    consts = consts or {}
    if isinstance(node, ast.Constant) and isinstance(node.value, int) and not isinstance(node.value, bool):
        return node.value
    if isinstance(node, ast.Name):
        return NAMED.get(node.id, consts.get(node.id, 0))
    if isinstance(node, ast.Attribute):
        return NAMED.get(node.attr, consts.get(node.attr, 0))
    if isinstance(node, ast.BinOp) and isinstance(node.op, ast.BitOr):
        return _bits(node.left, consts) | _bits(node.right, consts)
    if isinstance(node, ast.IfExp):   # `NT_FLAGS if os.name == "nt" else 0`
        return _bits(node.body, consts) | _bits(node.orelse, consts)
    return 0


def _names_flag(node) -> bool:
    return any(isinstance(n, (ast.Name, ast.Attribute)) and (getattr(n, "id", None) or getattr(n, "attr", None)) in NAMED for n in ast.walk(node))


def hits_in(src: str, name: str = "<src>") -> list[str]:
    tree = ast.parse(src)
    consts = {}
    for n in tree.body:   # module-level int constants (NT_FLAGS = ...), resolved in order
        if isinstance(n, ast.Assign) and len(n.targets) == 1 and isinstance(n.targets[0], ast.Name):
            consts[n.targets[0].id] = _bits(n.value, consts)
    checked = []
    for n in ast.walk(tree):
        if isinstance(n, ast.keyword) and n.arg == "creationflags":
            checked.append(n.value)
        elif isinstance(n, (ast.Assign, ast.AnnAssign)) and n.value is not None:
            targets = n.targets if isinstance(n, ast.Assign) else [n.target]
            if any("FLAG" in (getattr(t, "id", None) or getattr(t, "attr", None) or "").upper() for t in targets):
                checked.append(n.value)
        elif isinstance(n, ast.BinOp) and isinstance(n.op, ast.BitOr) and _names_flag(n):
            checked.append(n)
    out = []
    for v in checked:
        b = _bits(v, consts)
        if b & DETACHED and b & NO_WINDOW:
            out.append(f"{name}:{v.lineno}: {ast.get_source_segment(src, v) or hex(b)}")
    return sorted(set(out))


def test_lint_catches_the_farm_feeder_and_dispatch_spellings():
    """The 12-17 spellings are hits; the fixed ones are not."""
    assert hits_in("NT_FLAGS = 0x08000000 | 0x00000008 | 0x00000200\n")   # farm_feeder before 0c8efb48e1, dispatch.py:95 before this fix
    assert hits_in("import subprocess\nsubprocess.Popen(a, creationflags=subprocess.DETACHED_PROCESS | subprocess.CREATE_NO_WINDOW)\n")
    assert hits_in("FLAGS = 0x08000008\n") and hits_in("p(a, creationflags=0x08000008)\n")
    assert not hits_in("NT_FLAGS = 0x08000000 | 0x00000200\n")             # the fix: no window + new process group
    assert not hits_in("flags = 0x00000008 | 0x00000200 | 0x00004000\n")   # detached alone is outside this lint
    assert not hits_in("x = 1 | 2\n")


def test_no_detached_plus_no_window_under_tools_and_scripts():
    me = Path(__file__).resolve()
    hits = []
    for top in ("tools", "scripts"):
        for f in (ROOT / top).rglob("*.py"):
            if f.resolve() == me or any(p in ("__pycache__", "3rdparty", "node_modules") for p in f.parts):
                continue
            try:
                src = f.read_text(encoding="utf-8", errors="replace")
                hits += hits_in(src, f.relative_to(ROOT).as_posix())
            except (SyntaxError, ValueError):
                continue
    assert not hits, ("DETACHED_PROCESS (0x8) voids CREATE_NO_WINDOW: the child's console children open VISIBLE windows on the owner's desktop "
                      "(12-17 farm_feeder: 17 windows). Use console_child.child_kwargs() or CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP:\n  "
                      + "\n  ".join(hits))


# ---------------------------------------------------------------------------------------------------------------------------------------------------
# 12-17 12:38 (owner: "still getting some python windows popping up on my desktop"): with DETACHED gone, the watchdog farm pass still started
# `py -3 farm_feeder.py mac-start <sha>` (CREATE_NO_WINDOW | NEW_PROCESS_GROUP, from ClaudeWatch); the py.exe launcher's python.exe child showed a
# VISIBLE console titled ...\py.exe. Children are spawned with console_child.python_exe() (the real python.exe), never the launcher.
LAUNCHER_ALLOW = {
    "tools/ops/merge_run.py": "foreground re-exec under a NEWER interpreter (py -3 picks it); run_console + subprocess.call, waits",
    "scripts/console_child.py": "python_exe(): ONE hidden (CREATE_NO_WINDOW), captured lookup of the launcher's python.exe path, frozen exes only",
}


def launcher_hits_in(src: str, name: str = "<src>") -> list[str]:
    """Every list/tuple literal whose first two items are 'py', '-3' (an argv through the py.exe launcher), and every `PY = [...]`-style value."""
    out = []
    for node in ast.walk(ast.parse(src)):
        if isinstance(node, (ast.List, ast.Tuple)) and len(node.elts) >= 2 and all(isinstance(e, ast.Constant) for e in node.elts[:2]) \
                and [e.value for e in node.elts[:2]] == ["py", "-3"] and not (len(node.elts) > 2 and all(isinstance(e, ast.Constant) for e in node.elts)
                                                                               and isinstance(node, ast.Tuple)):
            out.append(f"{name}:{node.lineno}: {ast.unparse(node)[:80]}")
    return out


def test_launcher_lint_catches_the_12_17_spellings():
    assert launcher_hits_in('PY = ["py", "-3"] if os.name == "nt" and shutil.which("py") else [sys.executable]\n')   # watchdog/dispatch before
    assert launcher_hits_in('self.py = py or ([sys.executable] if not (os.name == "nt") else ["py", "-3"])\n')         # farm_feeder before
    assert launcher_hits_in('subprocess.Popen(["py", "-3", "x.py", "mac-start", sha], creationflags=0x08000200)\n')
    assert not launcher_hits_in('PY = console_child.python_exe()\n')
    assert not launcher_hits_in('out = [t for t in tokens if t not in ("py", "-3", "-B")]\n')   # a token filter, not an argv


def test_no_py_launcher_argv_under_tools_and_scripts():
    me = Path(__file__).resolve()
    hits = []
    for top in ("tools", "scripts"):
        for f in (ROOT / top).rglob("*.py"):
            rel = f.relative_to(ROOT).as_posix()
            if f.resolve() == me or rel in LAUNCHER_ALLOW or "/tests/" in f"/{rel}" or f.name.startswith("test_") \
                    or any(p in ("__pycache__", "3rdparty", "node_modules") for p in f.parts):
                continue
            try:
                hits += launcher_hits_in(f.read_text(encoding="utf-8", errors="replace"), rel)
            except (SyntaxError, ValueError):
                continue
    assert not hits, ("a python child through the py.exe launcher can open a VISIBLE console from a console-less parent (12-17 12:38 farm "
                      "mac-start): use console_child.python_exe() (or sys.executable) + console_child.child_kwargs():\n  " + "\n  ".join(hits))


def test_no_py_launcher_argv_in_the_live_ops_dir():
    """12-17: the ops-dir scripts (cx_feeder.py, tick.py, an old watchdog.py copy) still spawned `py -3` children. Read-only scan of the live ops
    dir's top-level *.py (MC2_OPS_DIR, else A:/Games/mc2-ops); skipped where it does not exist (CI, the Mac)."""
    import os  # noqa: PLC0415
    import pytest  # noqa: PLC0415
    ops = Path(os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok read-only lint of the live ops dir
    if not ops.is_dir():
        pytest.skip(f"no ops dir at {ops}")
    hits = []
    for f in sorted(ops.glob("*.py")):
        try:
            hits += launcher_hits_in(f.read_text(encoding="utf-8", errors="replace"), f.name)
        except (SyntaxError, ValueError):
            continue
    assert not hits, "ops-dir python children through the py.exe launcher (use sys.executable + CREATE_NO_WINDOW):\n  " + "\n  ".join(hits)


def test_python_exe_is_never_the_launcher():
    import sys  # noqa: PLC0415
    sys.path.insert(0, str(ROOT / "scripts"))
    import console_child  # noqa: PLC0415
    exe = console_child.python_exe()
    assert len(exe) == 1 and Path(exe[0]).name.lower() not in ("py.exe", "pyw.exe", "py") and Path(exe[0]).name.lower() != "pythonw.exe"
