"""The base zip ships a modkit/ folder so a zip-only player can follow every how-to page (release 0.1.3)."""
import ast
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
import console_child  # noqa: E402
import release_asset_guard as guard  # noqa: E402

LIST = REPO / "scripts/release_modkit_files.txt"
START_HERE = REPO / "scripts/release_modkit_start_here.txt"
# Developer-only paths the pages mention as an optional check; the kit says it does not carry them.
SOURCE_ONLY = {"scripts/run_smoke.py", "scripts/tests/test_mod_chassis.py"}
# Third-party modules the pages tell the modder to install (or Blender provides).
THIRD_PARTY = {"PIL", "numpy", "bpy", "mathutils"}
# Directories the kit's scripts put on sys.path (or run from) before importing.
SEARCH = ["tools", "scripts", "tools/blender_pipeline", "tools/blender_pipeline/tree_maker", "tools/mech_import"]
JUNK_NAMES = {"thumbs.db", ".ds_store", "desktop.ini"}
JUNK_SUFFIXES = {".pyc", ".pyo", ".obj", ".o", ".exe", ".dll", ".pdb", ".lib", ".bak", ".orig", ".tmp", ".log", ".zip", ".mc2pak", ".fst"}
MAX_FILE_BYTES = 400_000
MAX_TOTAL_BYTES = 2_500_000


def listed():
    return [l.strip() for l in LIST.read_text(encoding="utf-8").splitlines() if l.strip() and not l.startswith("#")]


def packaged():
    """What `git archive` of the list puts in modkit/: the tracked files under each listed path."""
    out = console_child.run_console(subprocess.check_output, ["git", "-C", str(REPO), "ls-files", "-z", "--", *listed()])
    # build_release.sh extracts with --exclude='.git*', so dotted git metadata never reaches the zip.
    return sorted(n for n in out.decode().split("\0")
                  if n and (REPO / n).is_file() and not any(p.startswith(".git") for p in n.split("/")))


def test_every_listed_path_is_tracked():
    tracked = set(packaged())
    for path in listed():
        assert any(n == path or n.startswith(path.rstrip("/") + "/") for n in tracked), f"{path} is not a tracked file or folder"


def test_modkit_carries_the_pages_and_the_scripts_they_name():
    files = set(packaged())
    assert {"docs/howto/README.md", "tools/mc2mod/mc2mod.py", "tools/fxlint/fxlint.py",
            "tools/blender_pipeline/tree_maker/generate.py", "tools/mech_import/gltf_to_agl.py",
            "docs/howto/examples/replace-a-texture/make_texture.py"} <= files
    missing = {}
    for page in (REPO / "docs/howto").rglob("*.md"):
        for name in re.findall(r"(?:docs/howto/)?(?:examples|tools|scripts)/[A-Za-z0-9_./-]+\.(?:py|json)", page.read_text(encoding="utf-8")):
            for candidate in (name, "docs/howto/" + name):
                if (REPO / candidate).is_file():
                    if candidate not in files and candidate not in SOURCE_ONLY:
                        missing[candidate] = page.name
                    break
    assert missing == {}


def test_modkit_python_is_import_closed():
    files = set(packaged())
    missing = {}
    for name in sorted(n for n in files if n.endswith(".py")):
        path = REPO / name
        tree = ast.parse(path.read_text(encoding="utf-8", errors="replace"))
        guarded = set()
        for node in ast.walk(tree):
            if isinstance(node, ast.Try) and any(h.type is not None and "ImportError" in ast.dump(h.type) for h in node.handlers):
                for stmt in node.body:
                    guarded |= {id(n) for n in ast.walk(stmt)}
        for node in ast.walk(tree):
            if id(node) in guarded:
                continue
            if isinstance(node, ast.Import):
                wanted = [(a.name, 0, False) for a in node.names]
            elif isinstance(node, ast.ImportFrom):
                module = node.module or ""
                wanted = [(module, node.level, False)] + [((module + "." + a.name).strip("."), node.level, True) for a in node.names]
            else:
                continue
            for module, level, optional in wanted:
                if level == 0 and (module.split(".")[0] in sys.stdlib_module_names or module.split(".")[0] in THIRD_PARTY):
                    continue
                bases = [path.parents[level - 1]] if level else [path.parent] + [REPO / d for d in SEARCH]
                hit = None
                for base in bases:
                    p = base.joinpath(*module.split("."))
                    for cand in (p.with_suffix(".py"), p / "__init__.py"):
                        if cand.is_file():
                            hit = cand
                            break
                    if hit:
                        break
                if hit is None:
                    if not optional and not (REPO / "tools" / module.split(".")[0]).is_dir():
                        missing[module] = name
                elif hit.relative_to(REPO).as_posix() not in files:
                    missing[module] = f"{name} -> {hit.relative_to(REPO).as_posix()} not in the modkit"
    assert missing == {}


def test_modkit_has_no_junk_and_stays_small():
    files = packaged()
    total = 0
    bad = []
    for name in files:
        p = Path(name)
        size = (REPO / name).stat().st_size
        total += size
        if (p.name.lower() in JUNK_NAMES or p.suffix.lower() in JUNK_SUFFIXES or "__pycache__" in p.parts
                or any(part.startswith(("build", "out", "dist", ".")) for part in p.parts[:-1]) or size > MAX_FILE_BYTES):
            bad.append(name)
    assert bad == []
    assert 0 < total < MAX_TOTAL_BYTES, total


def test_modkit_passes_the_release_asset_guard(tmp_path):
    for name in packaged():
        target = tmp_path / "modkit" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((REPO / name).read_bytes())
    (tmp_path / "modkit" / "START-HERE.txt").write_bytes(START_HERE.read_bytes())
    assert guard.scan(tmp_path) == []


def test_packager_stages_the_modkit_from_the_list():
    script = (REPO / "scripts/build_release.sh").read_text(encoding="utf-8")
    assert "scripts/release_modkit_files.txt" in script and "--prefix=modkit/" in script
    assert 'modkit/START-HERE.txt' in script and "release_modkit_start_here.txt" in script


def test_start_here_and_guides_point_at_the_kit():
    text = START_HERE.read_text(encoding="utf-8")
    assert text.isascii()
    for path in re.findall(r"^\s+((?:docs|tools)/\S+)", text, re.M):
        assert any(n.startswith(path.rstrip("/")) for n in packaged()), path
    install = (REPO / "INSTALL.txt").read_text(encoding="utf-8")
    making = install[install.index("MAKING MODS"):install.index("IMPORTING YOUR OWN CAMPAIGNS")]
    assert "modkit" in making and "github.com/ThranduilsRing/mc2-vulkan-remastered" in making
    howto = (REPO / "docs/howto/README.md").read_text(encoding="utf-8")
    assert "`modkit`" in howto and "are NOT in the zips" not in howto
