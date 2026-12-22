"""BACKGROUND-LAUNCH ratchet: the checker must fail on synthetic bad input.

WHY: a checker nobody has watched fail is indistinguishable from one that
cannot. `--selftest` builds throwaway trees containing a raw engine Popen, an
unflagged console child and an unmarked .bat launcher, and asserts each is
caught (and that the sanctioned forms pass). The second test asserts the real
tree passes the launch rules, including the child-spawn ratchet.
"""
import ast
import ntpath
import shlex
import subprocess
import sys
from pathlib import Path
import os as _os, sys as _sys  # noqa: E401
_sys.path.append(_os.path.join(_os.path.dirname(_os.path.abspath(__file__)), "..", "..", "scripts"))
import console_child  # noqa: E402  (windowless console children without a conhost each; scripts/console_child.py)

SCRIPT = Path(__file__).resolve().parents[1] / "check-background-launch.py"


def _run(*args):
    return subprocess.run([sys.executable, str(SCRIPT), *args],
                          capture_output=True, text=True, timeout=300, **console_child.child_kwargs(redirected=True))


def test_selftest_catches_each_rule():
    r = _run("--selftest")
    assert r.returncode == 0, r.stdout + r.stderr


def test_real_tree_is_clean():
    r = _run("--quiet")
    assert r.returncode == 0, r.stdout + r.stderr


def test_git_uses_shared_console_helper():
    root = SCRIPT.parents[1]
    files = console_child.run_console(subprocess.check_output,
        ["git", "ls-files", "--", "scripts", "tools"], cwd=root, text=True,
    ).splitlines()
    violations = []
    for name in files:
        if not name.endswith(".py"):
            continue
        source = (root / name).read_text(encoding="utf-8-sig")
        src_lines = source.splitlines()
        if "git" not in source.lower():
            continue
        tree = ast.parse(source, filename=name)
        methods = {"run", "call", "check_call", "check_output", "Popen"}
        launches = {"subprocess." + method for method in methods}
        assignments = {}
        for node in ast.walk(tree):
            if isinstance(node, ast.ImportFrom) and node.module == "subprocess":
                launches.update(alias.asname or alias.name for alias in node.names
                                if alias.name in methods)
            if isinstance(node, ast.Import):
                launches.update((alias.asname or alias.name) + "." + method
                                for alias in node.names if alias.name == "subprocess"
                                for method in methods)
            if isinstance(node, ast.Assign):
                for target in node.targets:
                    if isinstance(target, ast.Name):
                        assignments.setdefault(target.id, []).append(node.value)
        for node in ast.walk(tree):
            if not isinstance(node, ast.Call) or ast.unparse(node.func) not in launches:
                continue
            argv = node.args[0] if node.args else next(
                (kw.value for kw in node.keywords if kw.arg == "args"), None)
            if isinstance(argv, ast.Name) and len(assignments.get(argv.id, ())) == 1:
                argv = assignments[argv.id][0]
            while isinstance(argv, ast.BinOp) and isinstance(argv.op, ast.Add):
                argv = argv.left
            if isinstance(argv, (ast.List, ast.Tuple)) and argv.elts:
                argv = argv.elts[0]
                program = argv.value if isinstance(argv, ast.Constant) else None
            elif isinstance(argv, ast.Constant) and isinstance(argv.value, str):
                lexer = shlex.shlex(argv.value, posix=False)
                lexer.whitespace_split = True
                try:
                    program = next(lexer, "").strip("\"'")
                except ValueError:
                    program = None
            else:
                program = None
            if isinstance(program, str) and ntpath.basename(program).lower() in {"git", "git.exe"}:
                if "background-launch: allow" in src_lines[node.lineno - 1]:
                    continue  # explicit reasoned allow marker (check_background_launch convention)
                violations.append(f"{name}:{node.lineno}")
    assert not violations, "Route Git through console_child.run_console\n" + "\n".join(violations)


def test_allow_json_keys_are_unique():
    import json
    root = SCRIPT.parents[1]
    def unique(pairs):
        result = {}
        for key, value in pairs:
            assert key not in result, f"duplicate allowlist key: {key}"
            result[key] = value
        return result
    for path in (root / "scripts").rglob("*allow*.json"):
        json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique)
    for path in (root / "tests").rglob("*allow*.json"):
        json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique)


def _checker():
    import importlib.util
    spec = importlib.util.spec_from_file_location("check_background_launch_mod", SCRIPT)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


def _problems(tmp_path, body, name="scripts/fixture_launch.py"):
    mod = _checker()
    f = tmp_path / name
    f.parent.mkdir(parents=True, exist_ok=True)
    f.write_text(body, encoding="utf-8", newline="\n")
    problems, _launches, _extras = mod.check(tmp_path, use_git=False)
    return [p for p in problems if p.startswith(name)]


def test_cursor_write_found_by_dynamic_lookup_in_production_scan(tmp_path):
    body = "import ctypes\nu = ctypes.windll.user32\ngetattr(u, 'SetCursorPos')(1, 2)\n"
    assert any("SetCursorPos" in p for p in _problems(tmp_path, body))


def test_python_variant_does_not_cancel_engine_variant(tmp_path):
    body = ("import subprocess, sys\n"
            "def helper():\n"
            "    cmd = [sys.executable, 'helper.py']\n"
            "    return subprocess.run(cmd)\n"
            "def game():\n"
            "    cmd = ['mc2.exe']\n"
            "    return subprocess.Popen(cmd)\n")
    assert any("launches the engine" in p for p in _problems(tmp_path, body))
