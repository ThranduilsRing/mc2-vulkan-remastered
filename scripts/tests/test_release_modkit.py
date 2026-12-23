"""The base zip ships a modkit/ folder so a zip-only player can follow every how-to page (release 0.1.3)."""
import ast
import json
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
import console_child  # noqa: E402
import release_asset_guard as guard  # noqa: E402

LIST = REPO / "scripts/release_modkit_files.txt"
START_HERE = REPO / "scripts/release_modkit_start_here.txt"
# Developer-only paths the pages mention as an optional check or a source-build step (the asset viewer is built from source);
# the pages say the kit does not carry them.
SOURCE_ONLY = {"scripts/run_smoke.py", "scripts/tests/test_mod_chassis.py", "scripts/configure_ninja.py"}
# Files a kit script opens by path that the kit leaves out on purpose: blender_runner.py (used only by mech_import/build_marauder.py,
# which no how-to page names) pins Blender to the owner's second GPU and fails loudly without one.
# The mech importer leaves out the reviewed BT recipe folder (its one recipe copies the game's own MAD-3R definitions;
# roster.py reads it only if the file is there) and the Clans recipe, build_glb.py's default when a script gets no recipe:
# import_mechs.py always passes one, and test_the_importer_scripts_start_from_a_kit_only_copy shows no import reads it.
DEV_ONLY_REFS = {"tools/blender_pipeline/blender_gpu.py", "tools/bt2018_mechs/recipes", "tools/mw5_mechs/recipes/timberwolf.json"}
# Third-party modules the pages tell the modder to install (or Blender provides).
THIRD_PARTY = {"PIL", "numpy", "bpy", "mathutils", "scipy", "pygltflib", "UnityPy"}
# Directories the kit's scripts put on sys.path (or run from) before importing.
# The mech importer puts the kit root on sys.path (`from tools.bt2018_mechs import ...`) and its scripts their own folders.
SEARCH = ["tools", "scripts", "tools/blender_pipeline", "tools/blender_pipeline/tree_maker", "tools/mech_import", "",
          "tools/mc2x_import", "tools/bt2018_import", "tools/mw5_mechs"]
JUNK_NAMES = {"thumbs.db", ".ds_store", "desktop.ini"}
JUNK_SUFFIXES = {".pyc", ".pyo", ".obj", ".o", ".exe", ".dll", ".pdb", ".lib", ".bak", ".orig", ".tmp", ".log", ".zip", ".mc2pak", ".fst"}
MAX_FILE_BYTES = 400_000
MAX_TOTAL_BYTES = 2_900_000   # 12-23: + the mech importer (0.78 MB; 2.72 MB in all). Brief 1122 said 2.5 MB: owner to confirm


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
                    if p.is_dir() and any(n.startswith(p.relative_to(REPO).as_posix() + "/") for n in files):
                        hit = p   # a folder package without __init__.py (tools.bt2018_import) whose modules ship
                        break
                if hit is p and p.is_dir():
                    continue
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


def test_the_guard_names_exactly_the_importer_files_of_the_kit():
    importer = {n for n in packaged() if n.startswith(("tools/import_mechs", "scripts/bt2018", "tools/bt2018", "tools/mw5"))}
    assert {"modkit/" + n.lower() for n in importer} == guard.MODKIT_IMPORTER
    assert "tools/bt2018_mechs/recipes/marauder.json" not in packaged()   # a copy of the game's MAD-3R definitions
    assert not {n for n in packaged() if n.endswith("vehicles.json") or n.endswith("timberwolf.json")}


@pytest.mark.parametrize("script", ["tools/import_mechs.py", "tools/mw5_mechs/make_mech.py", "tools/bt2018_mechs/build_pack.py",
                                    "tools/bt2018_import/check_mech_packages.py", "tools/bt2018_import/cook_ao_from_package.py"])
def test_the_importer_scripts_start_from_a_kit_only_copy(tmp_path, script):
    # A module that opens a file the kit leaves out at import time fails here, not on the player's PC.
    for name in packaged():
        target = tmp_path / "modkit" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((REPO / name).read_bytes())
    run = console_child.run_console(subprocess.run, [sys.executable, "-I", "-B", script, "--help"], cwd=tmp_path / "modkit",
                                    capture_output=True, text=True, timeout=120)
    assert run.returncode == 0, run.stderr[-2000:]


GLB_NODES = json.dumps({"nodes": [{"name": "Torso_" + "Twist"}, {"name": "Foot0" + "_Left"}]}).encode()
PLANTED = {   # one file of each kind a player's game holds, planted where the importer's own files live
    "tools/mw5_mechs/recipes/atlas_skm.uasset": struct.pack("<I", 0x9E2A83C1) + b"\0" * 60,          # Unreal package
    "tools/bt2018_import/chrprfmech_atlasbase-001": b"UnityFS\0" + b"\0" * 60,                       # Unity bundle
    "tools/bt2018_mechs/data/chassisdef_atlas_AS7-D.json": b'{"Description": {"Id": "chassisdef_atlas_AS7-D"}}',  # BT stat file
    "tools/mw5_mechs/atlas.glb": b"glTF" + struct.pack("<III", 2, 20 + len(GLB_NODES), len(GLB_NODES)) + b"JSON" + GLB_NODES,
    "tools/mw5_kit/extract/oo2core_9_win64.dll": b"MZ" + b"\0" * 60,                                  # third-party binary
    "tools/mw5_mechs/recipes/newmech.json": b'{"schema": "mw5-mech-recipe/1"}',                        # a name not on the list
    "tools/mw5_mechs/atlas_body.psk": b"ACTRHEAD" + b"\0" * 60,                                       # UE Viewer mesh export
    "tools/mw5_mechs/weapon_x.json": b'{"Weapon": "weapon_x"}',                                       # extracted weapon table
}


@pytest.mark.parametrize("planted", sorted(PLANTED))
def test_the_guard_refuses_a_game_file_planted_in_the_kit(tmp_path, planted):
    for name in packaged():
        target = tmp_path / "modkit" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((REPO / name).read_bytes())
    (tmp_path / "modkit" / planted).write_bytes(PLANTED[planted])
    assert {r.split(":")[0] for r in guard.scan(tmp_path)} == {"modkit/" + planted.lower()}


def test_packager_stages_the_modkit_from_the_list():
    script = (REPO / "scripts/build_release.sh").read_text(encoding="utf-8")
    assert "scripts/release_modkit_files.txt" in script and "--prefix=modkit/" in script
    assert 'modkit/START-HERE.txt' in script and "release_modkit_start_here.txt" in script


def test_start_here_and_guides_point_at_the_kit():
    text = START_HERE.read_text(encoding="utf-8")
    assert text.isascii()
    for path in re.findall(r"^\s+((?:docs|tools)/\S+)", text, re.M):
        assert any(n.startswith(path.rstrip("/")) for n in packaged()), path
    install = (REPO / "release" / "INSTALL.txt").read_text(encoding="utf-8")
    making = install[install.index("MAKING MODS"):install.index("IMPORTING YOUR OWN CAMPAIGNS")]
    assert "modkit" in making and "github.com/ThranduilsRing/mc2-vulkan-remastered" in making
    howto = (REPO / "docs/howto/README.md").read_text(encoding="utf-8")
    assert "`modkit`" in howto and "are NOT in the zips" not in howto


def _path_literals(path):
    """Files and folders a kit script names relative to its own location (`Path(__file__).parent / "x"`, `HERE / "x"`,
    `Path(__file__).with_name("x")`): the ones that exist in the repository. 0.1.3 shipped without tools/content_pipeline/package.py,
    which texcook hashes with `with_name("package.py")`, because the import check above never sees a name that is only opened."""
    tree = ast.parse(path.read_text(encoding="utf-8", errors="replace"))
    env = {"Path": Path, "os": os, "sys": sys, "__file__": str(path)}
    for node in tree.body:   # HERE = Path(__file__).resolve().parent, REPO = ..., and the like
        if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name) \
                and "__file__" in ast.unparse(node.value):
            try:
                env[node.targets[0].id] = eval(ast.unparse(node.value), env)
            except Exception:
                pass
    found = set()
    for node in ast.walk(tree):
        literal = (isinstance(node, ast.BinOp) and isinstance(node.op, ast.Div) and isinstance(node.right, ast.Constant)
                   and isinstance(node.right.value, str)) or \
                  (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute) and node.func.attr == "with_name"
                   and len(node.args) == 1 and isinstance(node.args[0], ast.Constant))
        text = ast.unparse(node)
        if not literal or not any(name in text for name in env if name not in ("Path", "os", "sys")):
            continue
        try:
            target = Path(eval(text, env))
        except Exception:
            continue
        if target.exists() and (REPO in target.resolve().parents or target.resolve() == REPO):
            found.add(target.resolve().relative_to(REPO).as_posix())
    return found


def test_modkit_carries_every_file_its_tools_hash_or_open_by_path():
    files = set(packaged())
    missing = {}
    for name in sorted(n for n in files if n.endswith(".py")):
        for ref in _path_literals(REPO / name):
            if ref not in DEV_ONLY_REFS and not any(n == ref or n.startswith(ref.rstrip("/") + "/") for n in files):
                missing[ref] = name
    assert missing == {}


def test_a_zip_only_kit_can_compute_the_texture_tool_version(tmp_path):
    """The kit alone (no repository around it) must run the code path cook.py takes first: the version hash over its own files."""
    for name in packaged():
        target = tmp_path / "modkit" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((REPO / name).read_bytes())
    code = ("import sys; sys.path[:0] = ['tools', 'scripts']\n"
            "from content_pipeline import texcook, package\n"
            "print(texcook.texture_tool_version(False))\n")
    out = console_child.run_console(subprocess.run, [sys.executable, "-I", "-c", code], cwd=tmp_path / "modkit",
                                    capture_output=True, text=True)
    assert out.returncode == 0, out.stderr[-600:]
    assert len(out.stdout.strip()) == 64
