"""The engine zip's importer file set must be import-closed: a missing module only shows on a player's install."""
import ast
from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[2]
LIST = REPO / "scripts/release_importer_files.txt"
# Packaging-time entry points: release_import.py drives them, the in-game importer never calls them.
BUILD_ONLY = {"release_campaigns", "write_release_campaigns"}
# Third-party modules a player's Python must provide; psutil is only imported on non-Windows platforms.
THIRD_PARTY = {"PIL", "psutil"}
# Directories import_campaign.py and its helpers put on sys.path before importing.
SEARCH = ["tools", "tools/mc2_import", "tools/mc2x_import", "tools/mco_import", "scripts", "."]


def staged_files():
    files = set()
    for line in LIST.read_text(encoding="utf-8").splitlines():
        if line.strip() and not line.startswith("#"):
            path = REPO / line.strip()
            files |= {p for p in path.rglob("*.py") if "__pycache__" not in p.parts} if path.is_dir() else {path}
    return files


def skipped_nodes(tree):
    """Imports in packaging-only functions, or guarded by `except ImportError`, are not required at run time."""
    skip = set()
    for node in ast.walk(tree):
        guarded = isinstance(node, ast.Try) and any(
            h.type is not None and "ImportError" in ast.dump(h.type) for h in node.handlers)
        if guarded:
            for stmt in node.body:
                skip |= {id(n) for n in ast.walk(stmt)}
        if isinstance(node, ast.FunctionDef) and node.name in BUILD_ONLY:
            skip |= {id(n) for n in ast.walk(node)}
    return skip


def resolve(name, importer_dir):
    parts = name.split(".")
    for base in [importer_dir] + [REPO / d for d in SEARCH]:
        path = base.joinpath(*parts)
        if path.with_suffix(".py").is_file():
            return path.with_suffix(".py")
        if (path / "__init__.py").is_file():
            return path / "__init__.py"
        if path.is_dir():
            return path
    return None


def unresolved_imports():
    staged = staged_files()
    missing = {}
    todo, seen = [REPO / "tools/import_campaign.py"], set()
    while todo:
        module = todo.pop()
        if module in seen or module.suffix != ".py":
            continue
        seen.add(module)
        tree = ast.parse(module.read_text(encoding="utf-8", errors="replace"))
        skip = skipped_nodes(tree)
        for node in ast.walk(tree):
            if id(node) in skip:
                continue
            if isinstance(node, ast.Import):
                names = [(a.name, False) for a in node.names]
            elif isinstance(node, ast.ImportFrom) and node.level == 0 and node.module:
                # `from pkg import mod` may name a submodule or an attribute; only the package itself must resolve.
                names = [(node.module, False)] + [(f"{node.module}.{a.name}", True) for a in node.names]
            else:
                continue
            for name, optional in names:
                top = name.split(".")[0]
                if top in sys.stdlib_module_names or top in THIRD_PARTY:
                    continue
                hit = resolve(name, module.parent)
                if hit is None:
                    if not optional:
                        missing[name] = module.relative_to(REPO).as_posix()
                    continue
                if hit.is_file():
                    if hit not in staged:
                        missing[name] = f"{module.relative_to(REPO).as_posix()} -> {hit.relative_to(REPO).as_posix()} not staged"
                    todo.append(hit)
    return missing


def test_every_importer_import_resolves_inside_the_staged_set():
    assert unresolved_imports() == {}


def test_packager_stages_exactly_the_listed_files():
    script = (REPO / "scripts/build_release.sh").read_text(encoding="utf-8")
    assert "scripts/release_importer_files.txt" in script
    assert all((REPO / line.strip()).exists() for line in LIST.read_text(encoding="utf-8").splitlines()
               if line.strip() and not line.startswith("#"))


def test_no_control_bytes_in_tracked_scripts_and_tools():
    """A literal NUL inside a shell heredoc silently breaks the packaging step and makes git treat the file as binary."""
    import subprocess
    sys.path.insert(0, str(REPO / "scripts"))
    import console_child
    tracked = console_child.run_console(
        subprocess.check_output, ["git", "-C", str(REPO), "ls-files", "-z", "--", "scripts", "tools"]
    ).decode().split("\0")
    allowed = {9, 10, 13}
    # Control bytes already present at base 6b298bbc7, outside the release path; fix them in their own lane.
    inherited = {"scripts/tests/test_frame_gpu_holes.py", "tools/save_inspect.py"}
    bad = {}
    for name in tracked:
        if not name.endswith((".sh", ".py", ".txt")) or name in inherited or not (REPO / name).is_file():
            continue
        found = sorted({b for b in (REPO / name).read_bytes() if b < 32 and b not in allowed})
        if found:
            bad[name] = found
    assert bad == {}


def test_player_import_guide_uses_a_command_the_release_ships():
    """The release asset guard allows no .bat besides run-editor.bat, so the guide must give the importer command itself."""
    guide = (REPO / "docs/modding/IMPORT-CAMPAIGNS.md").read_text(encoding="utf-8")
    assert r"tools\import_campaign.py" in guide
    assert "tools/import_campaign.py" in LIST.read_text(encoding="utf-8")
