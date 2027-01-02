#!/usr/bin/env python3
"""Build personal-use mech mods from your own installed games; never share the output.

Runs from the game's modkit folder or a source checkout:  py -3 tools/import_mechs.py --install .. --check
Python dependencies: numpy scipy Pillow pygltflib UnityPy (BT only).
Native tools are discovered on PATH, in their environment variables, or common
tool directories. Extracted game bytes and logs stay in the system temp folder.
"""
from __future__ import annotations

import argparse
import atexit
from concurrent import futures
from datetime import datetime
import fnmatch
import importlib.metadata
import importlib.util
import json
import os
from pathlib import Path
import platform
import queue
import re
import shutil
import string
import subprocess
import sys
import tempfile
import threading

sys.dont_write_bytecode = True   # nothing is written into the tool's own folder, not even __pycache__
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "scripts"))
import console_child

LAYOUTS = {"mw5": "MW5Mercs/Content/Paks", "clans": "MW5Clans/Content/Paks",
           "bt": "BattleTech_Data/StreamingAssets/data/assetbundles"}
GAME_NAMES = {"bt": "BattleTech", "mw5": "MechWarrior 5", "clans": "MW5 Clans"}
# Folders a launcher or a player puts games in, looked for (one level deep) on every drive.
COMMON_FOLDERS = ("Games", "Epic Games", "GOG Games", "SteamLibrary/steamapps/common", "Program Files/Epic Games",
                  "Program Files (x86)/GOG Galaxy/Games", "Program Files (x86)/Steam/steamapps/common")
PERSONAL_USE = "Personal use, do not share."
# The DLCs as the shop writes them; the pak holds each as /Game/DLC<n>. Whether a player owns one is not in any file: the importer only
# sees whether its files are there.
MW5_DLC_NAMES = {1: "Heroes of the Inner Sphere", 2: "Legend of the Kestrel Lancers", 3: "Call to Arms", 4: "Rise of Rasalhague",
                 5: "The Dragon's Gambit", 6: "Solaris Showdown", 7: "Shadow of Kerensky"}
# Chassis of the MW5 pak with a body mesh and no recipe of ours (the 31 of the 17b report).
MW5_NO_RECIPE = ("charger", "bullshark")
# BattleTech roster mechs only a DLC carries: as bundles of their own, or inside one of the three DLC bundles (convert_bundle looks there).
BT_DLC_BUNDLES = ("flashpoint", "heavymetal", "urbanwarfare")
BT_DLC_ONLY = ("annihilator", "archer", "assassin", "bullshark", "crab", "cyclops", "flea", "hatchetman", "javelin", "phoenixhawk",
               "raven", "rifleman", "vulcan")
WINDOWS_ONLY = "MechWarrior 5: Windows only"   # its extractor and UE Viewer are Windows programs
BT_LEFT_OUT = "left out: needs Flashpoint / Urban Warfare / Heavy Metal"
LEFT = "LEFT"   # result of a mech the player's copy has no files for: not a fault
METALS = ("Base Metal", "Gun Metal", "Black Metal", "Steel", "Aluminum", "Matte", "Anodized", "Sensor")
INTERIOR_MAX_BYTES = 64 << 20   # the game reader refuses a cockpit file over 64 MB (code/pilot_drive.cpp loadInterior)


def allowed(path):
    """MC2_IMPORT_SKIP_DRIVES=I,J,K keeps the search and every game path off those drives (empty: none skipped)."""
    skip = {d.strip().rstrip(":").upper() + ":" for d in os.environ.get("MC2_IMPORT_SKIP_DRIVES", "").replace(";", ",").split(",") if d.strip()}
    return path.drive.upper() not in skip


def readable(path, list_dir=False):
    """A file's text or a folder's sub-folders; empty where Windows denies the read, so one locked folder never stops the search."""
    try:
        return [p for p in path.iterdir() if p.is_dir()] if list_dir else path.read_text(encoding="utf-8-sig", errors="replace")
    except OSError:
        return [] if list_dir else ""


def detect(steam_roots, epic_dir, common_roots):
    """Inspect launcher metadata and one level of common game directories only."""
    candidates = []
    for steam in steam_roots:
        if not allowed(steam):
            continue
        libraries = [steam]
        vdf = steam / "steamapps/libraryfolders.vdf"
        if vdf.is_file():
            libraries += [Path(s.replace("\\\\", "\\")) for s in
                          re.findall(r'"path"\s*"([^"\r\n]+)"', readable(vdf))]
        for library in libraries:
            if not allowed(library):
                continue
            for manifest in (library / "steamapps").glob("appmanifest_*.acf"):
                match = re.search(r'"installdir"\s*"([^"\r\n]+)"', readable(manifest))
                if match:
                    candidates.append(library / "steamapps/common" / match[1])
    if allowed(epic_dir):
        for manifest in epic_dir.glob("*.item"):
            try:
                candidates.append(Path(json.loads(readable(manifest))["InstallLocation"]))
            except (ValueError, KeyError):
                continue
    for root in common_roots:
        if allowed(root) and root.is_dir():
            candidates.extend(readable(root, list_dir=True))
    found = {}
    for candidate in candidates:
        if allowed(candidate):
            for kind, layout in LAYOUTS.items():
                if kind not in found and (candidate / layout).is_dir():
                    found[kind] = candidate.resolve()
    return found


def drives():
    """Every fixed drive on this PC, whatever its letter (no network, optical or card drives)."""
    if os.name != "nt":
        return [Path("/")]
    import ctypes
    fixed = ctypes.windll.kernel32.GetDriveTypeW
    letters = os.listdrives() if hasattr(os, "listdrives") else [f"{c}:\\" for c in string.ascii_uppercase]
    return [Path(d) for d in letters if allowed(Path(d)) and fixed(str(d)) == 3]


def common_roots(roots):
    return [root / folder for root in roots for folder in COMMON_FOLDERS]


def overlap(a, b):
    return a.is_relative_to(b) or b.is_relative_to(a)


def separation_error(install, work, games):
    """Never write into a source game or into the tool's own folder. The tool itself may sit inside the install
    (<install>/modkit): only the install's mods folder is written there."""
    for kind, game in games.items():
        for path, what in ((install, "the MC2 install"), (work, "the temp folder"), (ROOT, "the tool folder")):
            if overlap(game, path):
                return f"the {GAME_NAMES[kind]} folder {game} and {what} {path} must be separate"
    for path, what in ((install / "mods", "the install's mods folder"), (work, "the temp folder")):
        if overlap(path, ROOT):
            return f"{what} {path} must be outside the tool folder {ROOT}"
    if overlap(work, install):
        return f"the temp folder {work} must be outside the MC2 install {install}"
    return None


def tool(name, env, candidates):
    for value in [os.environ.get(env, ""), shutil.which(name) or "", *map(str, candidates)]:
        if value and allowed(Path(value)) and Path(value).is_file():
            return str(Path(value).resolve())
    return None


CHILDREN, STOPPED, STARTING = set(), threading.Event(), threading.Lock()


def run(cmd, log, env=None, ok=(0,)):
    """One program, below normal priority (child_kwargs; what it starts inherits that), its output in `log`."""
    with log.open("w", encoding="utf-8") as stream:
        with STARTING:   # no program starts once stop_children() has looked
            if STOPPED.is_set():
                raise RuntimeError("stopped")
            child = subprocess.Popen(list(map(str, cmd)), stdout=stream, stderr=subprocess.STDOUT,
                                     env=env, **console_child.child_kwargs(redirected=True))
            CHILDREN.add(child)
        try:
            code = child.wait()
        except BaseException:   # Ctrl+C
            kill_tree(child)
            raise
        finally:
            CHILDREN.discard(child)
    if code not in ok:
        raise RuntimeError(f"exit {code}; see {log}")


def kill_tree(child):
    if os.name == "nt":
        subprocess.run(["taskkill", "/PID", str(child.pid), "/T", "/F"], capture_output=True, **console_child.child_kwargs(redirected=True))
    else:
        child.kill()


def stop_children():
    with STARTING:
        STOPPED.set()
        running = list(CHILDREN)
    for child in running:
        kill_tree(child)


def end_with_children():
    """Windows ends every program this run started when the run itself ends, however it ends: a kill of the tree alone can miss a
    program that a builder thread starts while the tree is being killed. Without a job object all works as before."""
    if os.name != "nt":
        return
    import ctypes
    kernel = ctypes.WinDLL("kernel32")
    kernel.CreateJobObjectW.restype = ctypes.c_void_p
    job = ctypes.c_void_p(kernel.CreateJobObjectW(None, None))   # never closed: Windows closes it with this process
    limits = (ctypes.c_uint32 * 36)()   # JOBOBJECT_EXTENDED_LIMIT_INFORMATION; [4] is LimitFlags
    limits[4] = 0x2000   # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if job and kernel.SetInformationJobObject(job, 9, limits, ctypes.sizeof(limits)):
        kernel.AssignProcessToJobObject(job, ctypes.c_void_p(-1))   # -1: this process


def free_memory():
    """Free bytes of RAM, 0 when they cannot be read."""
    try:
        if os.name != "nt":
            return os.sysconf("SC_AVPHYS_PAGES") * os.sysconf("SC_PAGE_SIZE")
        import ctypes
        state = (ctypes.c_ulonglong * 8)(64)   # MEMORYSTATUSEX: its size, then all and free bytes
        return state[2] if ctypes.windll.kernel32.GlobalMemoryStatusEx(state) else 0
    except (OSError, ValueError, AttributeError):
        return 0


def worker_count(cores, free_bytes, mechs, per_worker=3 * 2**30, spare_cores=2):
    """How many mechs are built side by side: two cores stay free for the player. One bake took 1.1 GB at its peak (Atlas)."""
    return max(1, min(cores - spare_cores, free_bytes // per_worker, mechs))


KTX_HOW = ("You need the free program KTX-Software (version 4.4 or newer) from Khronos. Download and install it from "
           "https://github.com/KhronosGroup/KTX-Software/releases/tag/v4.4.2 , then start the import again. "
           "Nothing was imported and your game is unchanged.")
KTX_FOLDERS = [ROOT / "bin/ktx.exe"] + [Path(os.environ[v]) / sub / "KTX-Software/bin/ktx.exe" for v, sub in
               (("ProgramFiles", ""), ("ProgramFiles(x86)", ""), ("LOCALAPPDATA", "Programs")) if os.environ.get(v)]   # the installer's usual places
DOTNET_HOW = "Install .NET 8 SDK: https://dotnet.microsoft.com/download/dotnet/8.0 ; restart the terminal"


def probe(*cmd):
    """Output of a short query run (a version or a list), or "" when the program does not start or fails.
    A piece counts as found only when this shows the version the run needs, not because its name is on PATH."""
    try:
        return subprocess.run(list(map(str, cmd)), capture_output=True, text=True, timeout=60,
                              **console_child.child_kwargs(redirected=True)).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def dotnet_sdk():
    """dotnet when it can build and run Mw5Extract (net8.0, no roll-forward): an SDK of 8 or newer builds it, and only an
    8.x runtime runs it. A runtime alone puts dotnet on PATH but builds nothing; a newer SDK alone builds but cannot run it."""
    exe = shutil.which("dotnet")
    if not exe:
        return None
    sdk = any(int(major) >= 8 for major in re.findall(r"^(\d+)\.", probe(exe, "--list-sdks"), re.M))
    runtime = re.search(r"^Microsoft\.NETCore\.App 8\.", probe(exe, "--list-runtimes"), re.M)
    return exe if sdk and runtime else None


def ktx_tool():
    """(ktx when it is KTX-Software 4.4 or newer, the version it reports): the cookers pass `ktx create --assign-tf`, new in 4.4."""
    exe = tool("ktx", "KTX", KTX_FOLDERS)
    match = re.search(r"v(\d+)\.(\d+)\.\d+", probe(exe, "--version")) if exe else None
    return (exe if match and (int(match[1]), int(match[2])) >= (4, 4) else None), match and match[0]


def unitypy_version():
    """(installed UnityPy version or None, the version the kit pins)."""
    pin = re.search(r"^UnityPy==(\S+)", (ROOT / "tools/bt2018_import/requirements.txt").read_text(), re.M)[1]
    try:
        return importlib.metadata.version("UnityPy"), pin
    except importlib.metadata.PackageNotFoundError:
        return None, pin


def requirements(kinds):
    """Every piece the named games need, found or not: (piece, games that need it, where it was found or None, how to get it)."""
    kinds = tuple(kinds)
    unreal = tuple(k for k in kinds if k in ("mw5", "clans"))
    pip = subprocess.list2cmdline([sys.executable, "-m", "pip", "install"])   # quoted: a path with spaces is pasted into Command Prompt
    # 3.14 reads the release's Zstandard stock.mc2pak (zipfile ZIP_ZSTANDARD).
    rows = [("Python 3.14 or newer", kinds, sys.version_info >= (3, 14) and platform.python_version(),
             f"Install Python 3.14 from https://www.python.org/downloads/ ; this is {platform.python_version()}")]
    rows += [(f"Python package {pip_name}", kinds, importlib.util.find_spec(module) and "installed",
              f"Install Python dependency: {pip} {pip_name}")
             for module, pip_name in [("numpy", "numpy"), ("scipy", "scipy"), ("PIL", "Pillow"), ("pygltflib", "pygltflib")]]
    if "bt" in kinds:
        unitypy, pin = unitypy_version()
        rows.append((f"Python package UnityPy {pin}", ("bt",), unitypy == pin and "installed",
                     f"Install bundle reader: {pip} -r {subprocess.list2cmdline([str(ROOT / 'tools/bt2018_import/requirements.txt')])}"
                     + (f" (this Python has UnityPy {unitypy})" if unitypy else "")))
    ktx, ktx_version = ktx_tool()
    rows.append(("KTX-Software 4.4+ (ktx)", kinds, ktx, KTX_HOW + (f" (this ktx is {ktx_version})" if ktx_version else "")))
    if unreal and os.name != "nt":
        rows.append((WINDOWS_ONLY, unreal, None, WINDOWS_ONLY))
    elif "mw5" in kinds:
        idle_helper = Path("A:/Games/mc2-ops/idle_run.py")  # drive-path: ok optional workstation wrapper used by make_mech.py
        if idle_helper.is_file():
            rows.append(("Python package psutil", ("mw5",), importlib.util.find_spec("psutil") and "installed",
                         f"Install workstation idle helper dependency: {pip} psutil"))
        rows.append(("UE Viewer (umodel_64)", ("mw5",),
                     tool("umodel_64", "UMODEL", [Path.home() / "Downloads/umodel_win32/umodel_64.exe"]),
                     "Attachments still need UE Viewer (MIT): https://www.gildor.org/en/projects/umodel ; set UMODEL to umodel_64.exe (not bundled)"))
    if unreal and os.name == "nt":
        rows.append((".NET 8 SDK (dotnet)", unreal, dotnet_sdk(), DOTNET_HOW))
    return rows


def check(games):
    """--check: what is installed, what is missing and the one command or page for each, in one list. Changes nothing."""
    kinds = ("bt", "mw5")
    print("GAMES")
    for kind in kinds:
        found = games.get(kind)
        print(f"  {'found' if found else 'missing':<8} {GAME_NAMES[kind]:<14} {found or f'not found: pass --{kind} <game folder>'}")
    print("TOOLS")
    blocked = not any(kind in games for kind in kinds)
    for piece, needs, found, how in requirements(kinds):
        print(f"  {'found' if found else 'MISSING':<8} {piece:<26} for {' and '.join(GAME_NAMES[k] for k in needs)}")
        if not found:
            print(f"           {how}")
            blocked |= any(kind in games for kind in needs)
    print("Ready: import with  py -3 tools/import_mechs.py --install .. --only atlas" if not blocked else
          "Not ready: install what is MISSING for your game, then run --check again")
    return int(blocked)


def preflight(games, work):
    """Report actionable prerequisites by game so one failure cannot mask another."""
    errors = {kind: [] for kind in games}
    env = os.environ.copy()
    env.update(TEMP=str(work), TMP=str(work), DOTNET_CLI_HOME=str(work / "dotnet-home"),
               NUGET_PACKAGES=str(work / "nuget"), PYTHONDONTWRITEBYTECODE="1")
    found = {}
    for piece, needs, where, how in requirements(games):
        found[piece] = where
        if not where:
            for kind in needs:
                errors[kind].append(how)
    ktx = found["KTX-Software 4.4+ (ktx)"]
    if ktx:
        try:
            run([ktx, "--version"], work / "ktx.log", env)
            env["KTX"] = ktx
        except (OSError, RuntimeError) as exc:
            print(f"ktx: {exc}")
            for issues in errors.values():
                issues.append(KTX_HOW)
    if found.get("UE Viewer (umodel_64)"):
        env["UMODEL"] = found["UE Viewer (umodel_64)"]
    if any(kind in games for kind in ("mw5", "clans")):
        if found.get(".NET 8 SDK (dotnet)"):
            try:
                run(["dotnet", "build", ROOT / "tools/mw5_kit/extract/Mw5Extract.csproj", "-c", "Release",
                     "--artifacts-path", work / "dotnet", "-p:RestoreLockedMode=true"],   # restore the shipped lock file; never rewrite it in the kit
                    work / "dotnet.log", env)
                env["MW5_EXTRACT_DLL"] = str(work / "dotnet/bin/Mw5Extract/release/Mw5Extract.dll")
            except (OSError, RuntimeError) as exc:
                for kind in ("mw5", "clans"):
                    if kind in errors:
                        errors[kind].append(f"Mw5Extract build failed ({exc}); install .NET 8 SDK and allow NuGet restore, then rerun")
    return env, errors


def extract(env, game, kind, request, out, work):
    req = work / "request.json"
    req.write_text(json.dumps(request), encoding="utf-8")
    cmd = ["dotnet", env["MW5_EXTRACT_DLL"], "--install", game, "--paks", game / LAYOUTS[kind],
           "--ue", "5.5" if kind == "clans" else "4.26", "--request", req, "--out", out]
    if kind == "clans" and env.get("MW5_USMAP"):
        cmd += ["--usmap", env["MW5_USMAP"]]
    if env.get("MW5_AES"):
        cmd += ["--aes", env["MW5_AES"]]
    run(cmd, work / "extract.log", env, ok=(0, 2))


def material_defaults(env, game, work):
    if env.get("MW5_MATERIAL_DEFAULTS"):
        # Accept an existing player-local extraction, never a developer install.
        params = json.loads(Path(env["MW5_MATERIAL_DEFAULTS"]).read_text())
        check_material_defaults(params)
        return
    out = work / "defaults"
    extract(env, game, "mw5", {"mesh": "", "packages": [
        "/Game/Objects/_common/Materials/PaintedMetals/PaintedMetal_MTL",
        "/Game/DLC7/Objects/Mechs/CLANS/_Common/ClanMech_PaintedMetal_MTL"]}, out, work)
    params = json.loads((out / "PaintedMetal_MTL.exports.json").read_text())[0]["Properties"]["CachedExpressionData"]["Parameters"]
    scalars = dict(zip((p["Name"] for p in params["RuntimeEntries"]["ParameterInfos"]), params["ScalarValues"]))
    vectors = dict(zip((p["Name"] for p in params["RuntimeEntries[1]"]["ParameterInfos"]),
                       ([v[c] for c in "RGBA"] for v in params["VectorValues"])))
    defaults = {"S": scalars, "V": vectors}
    # The common parent has one metal; the DLC7 parent supplies the eight-metal
    # palette used by the cooker. Read those defaults from this player's game.
    palette = out / "ClanMech_PaintedMetal_MTL.exports.json"
    if palette.is_file():
        params = json.loads(palette.read_text())[0]["Properties"]["CachedExpressionData"]["Parameters"]
        for info, value in zip(params["RuntimeEntries"]["ParameterInfos"], params["ScalarValues"]):
            defaults["S"].setdefault(info["Name"], value)
    if not palette.is_file():
        single_metal(defaults)   # no Shadow of Kerensky files: the base material's one metal stands for all eight
        print("Metal colours are simplified: the Shadow of Kerensky files are not in this copy", flush=True)
    check_material_defaults(defaults)
    path = work / "material-defaults.json"
    path.write_text(json.dumps(defaults))
    env["MW5_MATERIAL_DEFAULTS"] = str(path)


def single_metal(defaults):
    """The base material has one metal: every metal of the eight-metal bake that is missing takes its roughness and metallic."""
    scalars = defaults["S"]
    one = {field: scalars.get("Metal" + field) for field in ("Roughness", "Metallic")}
    if None in one.values():
        return   # no single metal to use: check_material_defaults says what is missing
    for metal in METALS:
        for field, value in one.items():
            scalars.setdefault(f"{metal} {field}", value)


def check_material_defaults(defaults):
    missing = [m + " " + field for m in METALS for field in ("Roughness", "Metallic")
               if m + " " + field not in defaults["S"]]
    if missing:
        raise RuntimeError("Installed PaintedMetal_MTL is incompatible with the existing eight-metal bake; missing "
                           + ", ".join(missing) + ". The cooker needs support for this game's material, or set "
                           "MW5_MATERIAL_DEFAULTS to matching player-extracted S/V defaults. Values will not be guessed")


def link_or_copy(source, dest):
    try:
        os.link(source, dest)
    except OSError:
        shutil.copy2(source, dest)


def base_install(install, stage):
    """Builders read base data here and write only mods; hardlinks avoid copying bytes."""
    shutil.copytree(install / "data", stage / "data", copy_function=link_or_copy)
    for path in install.glob("*.fst"):
        link_or_copy(path, stage / path.name)
    if (install / "paks/stock.mc2pak").is_file():   # a released game: its stock data is only here
        (stage / "paks").mkdir()
        link_or_copy(install / "paks/stock.mc2pak", stage / "paks/stock.mc2pak")


def mark_personal_use(mod_json):
    """Every pack built from a player's own game says so in its name and description; add the note where it is missing."""
    mod = json.loads(mod_json.read_text(encoding="utf-8"))
    name, description = mod.get("name", mod.get("id", "")), mod.get("description", "")
    if "personal use" not in name.lower():
        mod["name"] = f"{name} (personal use)".strip()
    if "do not share" not in description.lower():
        mod["description"] = f"{description} {PERSONAL_USE}".strip()
    if (mod.get("name"), mod.get("description")) != (name, description):
        mod_json.write_text(json.dumps(mod, indent=2) + "\n", encoding="utf-8")


def interior_problems(path):
    """What the game's cockpit reader would refuse in a cockpit_interior_*.glb: a broken container, a file over its 64 MB cap,
    pictures kept outside the file, or skin data it ignores. Interiors hold glass and pictures of their own, not data/tgl textures."""
    from tools.bt2018_mechs.glb_guard import validate_glb
    path = Path(path)
    bad = validate_glb(path)
    if path.stat().st_size > INTERIOR_MAX_BYTES:
        bad.append(f"{path.stat().st_size} bytes is over the reader's {INTERIOR_MAX_BYTES} byte limit")
    if bad:
        return bad
    length = int.from_bytes(path.read_bytes()[12:16], "little")
    doc = json.loads(path.read_bytes()[20:20 + length])
    if not doc.get("meshes") or any("uri" in image for image in doc.get("images", [])) or "skins" in doc:
        bad.append("needs a mesh, embedded pictures and no skin")
    return bad


def validate(pack, dump=None, log=None, only=None):
    """Check a pack's GLBs and package files; `only` (relative paths) leaves out the files that are not in it."""
    from tools.bt2018_mechs.glb_guard import skin_texture_problems, validate_glb
    broken = {}
    for glb in sorted(pack.rglob("*.glb")):
        rel = glb.relative_to(pack).as_posix()
        if only is not None and rel not in only:
            continue
        bad = interior_problems(glb) if fnmatch.fnmatch(glb.name, "cockpit_interior_*.glb") else             validate_glb(glb) + (skin_texture_problems(glb, [pack / "data" / "tgl"]) if (pack / "data" / "tgl").is_dir() else [])
        if bad:
            broken[rel] = bad
    if not list(pack.rglob("*.glb")) or not (pack / "mod.json").is_file():
        raise RuntimeError("builder produced no complete mod")
    mark_personal_use(pack / "mod.json")
    if broken:
        raise RuntimeError(f"pack GLB check: {broken}")
    packages = [rel.rsplit("/", 1)[-1] for rel in sorted(only or ()) if rel.endswith(".package.json")]
    if only is not None and not packages:   # a cockpit alone brings no package file
        return
    run([sys.executable, ROOT / "tools/bt2018_import/check_mech_packages.py", "--deploy", pack / "data/tgl",
         "--dump", dump or pack, *(["--only", ",".join(packages)] if packages else [])], log or pack.parent / "validate.log")


def publish_mw5(pack, target, log):
    """Merge into a sibling staging dir, validate what is new in it, then swap it in: a full disk or a kill during the copy
    leaves the installed pack as it was (swap_dir keeps a .bak that the next run restores).
    The stage shares the unchanged files with the installed pack (hard links), so nothing may write into one: a file the new pack
    brings is never linked, and mod.json, which validate may rewrite, is a copy."""
    from tools.bt2018_mechs.build_pack import recover_dir, swap_dir, target_lock
    with target_lock(target):   # a second importer is refused; recover, stage, validate and swap never interleave
        recover_dir(target)
        stage = target.parent / f".{target.name}.new-{os.getpid()}"

        def keep(old, new):
            rel = Path(new).relative_to(stage)
            if not (pack / rel).exists():
                (shutil.copy2 if rel == Path("mod.json") else link_or_copy)(old, new)
        try:
            if target.exists():
                shutil.copytree(target, stage, copy_function=keep)
            shutil.copytree(pack, stage, dirs_exist_ok=True)
            validate(stage, log=log, only={p.relative_to(pack).as_posix() for p in pack.rglob("*")})
            swap_dir(stage, target)
        except BaseException:
            shutil.rmtree(stage, ignore_errors=True)   # after a good swap there is no stage left
            raise


def check_installed(target, log, report):
    """Once per run, after its last publish: every mech in the installed pack, also those of earlier runs."""
    from tools.bt2018_mechs.build_pack import target_lock
    print("Checking all installed MechWarrior 5 mechs", flush=True)
    try:
        with target_lock(target):
            validate(target, log=log)
    except Exception as exc:
        report.append(("mw5", "(whole pack)", "FAIL", str(exc)))


def recipe_dlcs(recipe):
    """The DLC numbers whose files a recipe reads."""
    return {int(n) for n in re.findall(r"/Game/DLC(\d+)/", json.dumps(recipe))}


def missing_dlcs(env, game, work, recipes):
    """DLC numbers whose files this copy lacks: one probe package per DLC the recipes name, read before any work starts."""
    probes = {}
    for _, recipe in recipes:
        for path, n in re.findall(r'"(/Game/DLC(\d+)/[^"]*)"', json.dumps(recipe)):
            probes.setdefault(int(n), path.split(".")[0])
    if not probes:
        return set()
    out = work / "dlc-probe"
    try:
        extract(env, game, "mw5", {"mesh": "", "packages": list(probes.values())}, out, work)
        failed = {row["asset"] for row in json.loads((out / "bridge.json").read_text())}
    except (OSError, ValueError, RuntimeError, KeyError):
        return set()   # no answer is no claim: the mechs are tried and fail with their own text
    return {n for n, path in probes.items() if path in failed}


def left_out(recipe, missing):
    """The one line for a mech whose DLC files are not in this copy, or None."""
    gone = sorted(recipe_dlcs(recipe) & missing)
    return "left out: needs the DLC " + " and ".join(MW5_DLC_NAMES.get(n, f"DLC{n}") for n in gone) if gone else None


def parts_left_out(work):
    """The parts make_mech.py left off a mech that was built all the same, for its line in the table."""
    path = work / "parts.json"
    gone = [f"{source} ({why})" for source, _, _, why in json.loads(path.read_text()) if why] if path.is_file() else []
    return "; without " + ", ".join(gone) if gone else ""


def cockpit(recipe_path, recipe, dest, stage, pack, env, install, label):
    """Write the chassis' cockpit next to its mech and return the note for the table. Never raises: a cockpit that fails leaves the
    mech as it is and costs only its own file."""
    if "cockpit_interior" not in recipe:
        return "cockpit not made: this import tool has no cockpit recipe for this mech yet"
    print(f"{label}: cockpit\n", end="", flush=True)   # one write: builder threads share the output
    out = pack / "data/cockpits" / f"cockpit_interior_{recipe['mc2']['stem']}.glb"
    log = dest / "cockpit.log"
    try:
        run([sys.executable, ROOT / "tools/mw5_mechs/make_mech.py", "--recipe", recipe_path, "--work", dest,
             "--install", stage, "--cockpit-interior"], log, env)
        bad = interior_problems(out)
        if bad:
            raise RuntimeError("; ".join(bad))
        return f"cockpit made ({out.stat().st_size / 2**20:.1f} MB)"
    except (OSError, ValueError, RuntimeError) as exc:
        out.unlink(missing_ok=True)
        said = [line for line in readable(log).splitlines() if line.startswith("cockpit not made")]
        return f"cockpit not made: {(said[-1].split(':', 1)[1].strip() if said else exc)}"


def mercs(game, install, work, env, recipes, report, paint="camo", cockpits_only=False, workers=1):
    """Build the mechs in `workers` places (0: as many as this PC carries) and publish each as it is finished, one at a time. No file
    of the pack is shared by two mechs (mod.json has the same bytes in all), so the order of publishing changes nothing."""
    env = dict(env, MW5_INSTALL=str(game))
    recipes = [(p, r) for p, r in recipes if r.get("game", "mw5") == "mw5"]
    missing = missing_dlcs(env, game, work, recipes)
    for _, recipe in recipes:
        if left_out(recipe, missing):
            report.append(("mw5", recipe["family"], LEFT, left_out(recipe, missing)))
    recipes = [(p, r) for p, r in recipes if not left_out(r, missing)]
    material_defaults(env, game, work)
    workers = min(workers, len(recipes)) or 1 if workers else worker_count(os.cpu_count() or 1, free_memory(), len(recipes))
    places, publishing, rows = queue.SimpleQueue(), threading.Lock(), {}
    for k in range(workers):
        stage = work / (f"base-{k + 1}" if k else "base")
        base_install(work / "base" if k else install, stage)   # the first is on the temp drive: the others always link to it
        places.put(stage)
    print("Each cockpit adds about 1 minute and 7 MB to its mech (measured: Atlas 6.6 MB, Javelin 6.7 MB).", flush=True)

    def build(number, recipe_path, recipe):
        name = recipe["family"]
        # import_game.py moves its bar by "[n of m]": with one place by the mech that starts, with more by the mechs that are finished.
        label = f"[{number} of {len(recipes)}] {name}" if workers == 1 else f"{name} ({number} of {len(recipes)})"
        dest = work / name
        stage = places.get()
        pack = stage / "mods/mw5_mechs"
        try:
            dest.mkdir()
            if pack.exists():   # could not be removed after the mech before
                shutil.rmtree(pack)
            if cockpits_only:   # the installed pack keeps its mechs; only the cockpit file is added
                with publishing:   # between the two renames of a publish the installed pack is not there
                    there = (install / "mods/mw5_mechs/data/tgl" / f"{recipe['mc2']['stem']}.glb").is_file()
                if not there:
                    raise RuntimeError("not imported yet: run without --cockpits-only first")
                pack.mkdir(parents=True)
            else:
                print(f"{label}: body\n", end="", flush=True)
                run([sys.executable, ROOT / "tools/mw5_mechs/make_mech.py", "--recipe", recipe_path,
                     "--work", dest, "--install", stage, "--paint", paint], dest / "build.log", env)
                validate(pack)
            note = cockpit(recipe_path, recipe, dest, stage, pack, env, install, label)
            with publishing:
                publish_mw5(pack, install / "mods/mw5_mechs", dest / "publish-validate.log")
            failed = cockpits_only and note.startswith("cockpit not made")   # nothing else was done in this run: say so in the exit code
            note += parts_left_out(dest)   # empty in a cockpits-only run: no body is built there
            rows[number] = ("mw5", name, "FAIL" if failed else "PASS", f"{note}; log: {dest / 'build.log'}" if not cockpits_only else note)
        except Exception as exc:
            rows[number] = ("mw5", name, "FAIL", str(exc))
        finally:
            shutil.rmtree(pack, ignore_errors=True)
            places.put(stage)
        return rows[number]

    if workers > 1:
        print(f"{workers} mechs are built at the same time", flush=True)
    with futures.ThreadPoolExecutor(workers) as pool:
        waiting, finished = {pool.submit(build, n, *row) for n, row in enumerate(recipes, 1)}, 0
        try:
            while waiting:
                done, waiting = futures.wait(waiting, timeout=1, return_when=futures.FIRST_COMPLETED)   # a timeout: Ctrl+C gets through
                for job in done:
                    finished += 1
                    if workers > 1:
                        print(f"[{finished} of {len(recipes)}] {job.result()[1]}: {'finished' if job.result()[2] == 'PASS' else 'not made'}\n", end="", flush=True)
        except BaseException:
            pool.shutdown(wait=False, cancel_futures=True)
            stop_children()
            raise
    report += [rows[n] for n in sorted(rows)]
    if any(row[0] == "mw5" and row[2] == "PASS" for row in report):
        check_installed(install / "mods/mw5_mechs", work / "validate-all.log", report)


def clans(game, work, env, recipes, report):
    # Clans paths need verification against the player's build; never turn an
    # unverified bare model into a playable unit by guessing a recipe.
    name, recipe = next(((r["family"], r) for _, r in recipes if r["family"] == "timberwolf"),
                        (recipes[0][1]["family"], recipes[0][1]))
    env = dict(env)
    if not env.get("MW5_USMAP"):
        mappings = list(game.rglob("*.usmap"))
        if len(mappings) == 1:
            env["MW5_USMAP"] = str(mappings[0])
        else:
            report.append(("clans", name, "SKIP",
                "Missing matching UE5.5 .usmap for this Clans build. Set MW5_USMAP to a player-generated "
                "Mappings.usmap: with a compatible UE4SS installed by the player, use Dumpers > Generate .usmap "
                "(Ctrl+Numpad6), then copy the result outside the game. Instructions: "
                "https://docs.ue4ss.com/feature-overview/dumpers.html . This importer never launches or injects "
                "into Clans. Encrypted containers may additionally require MW5_AES."))
            return
    try:
        extract(env, game, "clans", {"mesh": recipe["extraction"]["mesh"]}, work / "native", work)
        bridge = json.loads((work / "native/bridge.json").read_text())
        if bridge or not (work / "native/mesh.json").is_file():
            raise RuntimeError(f"Clans mesh not decoded: {bridge}; see {work / 'extract.log'}")
        raise RuntimeError("Clans mesh extracted; a verified Clans material/loadout/attachment recipe is still required before pack building")
    except (OSError, ValueError, RuntimeError) as exc:
        report.append(("clans", name, "FAIL", f"{exc}; UE5.5 requires matching MW5_USMAP; encrypted containers may also need MW5_AES (not derived or bundled)"))


def merge_bt_pack(pack, target):
    from tools.bt2018_mechs import compile as compiler
    from tools.bt2018_mechs.build_pack import sha256, write_text

    fresh = json.loads((pack / "content/report.json").read_text())
    previous = json.loads((target / "content/report.json").read_text())
    merged = pack.with_name("bt2018_merged")
    shutil.copytree(target, merged)
    shutil.copytree(pack, merged, dirs_exist_ok=True)
    profiles = [json.loads(p.read_text()) for p in sorted((merged / "content").glob("*.profile.json"))]
    changed = ["data/defs/text/en_us/bt2018_mechs.fit"]
    write_text(merged / changed[0], compiler.emit_strings(profiles))
    for index, profile in enumerate(profiles):
        rel = f"data/objects/{profile['stem']}.csv"
        text = (merged / rel).read_text()
        for field, sid in zip(("DescIndex", "AbbrIndex"), compiler.string_ids(profile, index).values()):
            text = re.sub(rf"(?m)^({field},)\d+", rf"\g<1>{sid}", text)
        write_text(merged / rel, text)
        changed.append(rel)
    for key in ("generated", "assets", "stock_references_unmodified", "native_clip_counts", "clip_manifest", "profiles"):
        fresh[key] = {**previous[key], **fresh[key]}
    for rel in changed:
        fresh["generated"][rel] = sha256(merged / rel)
    write_text(merged / "content/report.json", json.dumps(fresh, indent=2) + "\n")
    return merged


def battletech(game, install, work, env, names, report):
    from tools.bt2018_import.convert_all_bt2018 import convert_bundle
    bundles = game / LAYOUTS["bt"]
    dump, conv, tex = work / "bt-dump", work / "conversions", work / "textures"
    conv.mkdir()
    tex.mkdir()
    rows = []
    no_dlc = not any((bundles / d).is_file() for d in BT_DLC_BUNDLES)
    gone = [n for n in names if n in BT_DLC_ONLY and no_dlc and not (bundles / f"chrprfmech_{n}base-001").exists()]   # before any work
    report += [("bt", n, LEFT, BT_LEFT_OUT) for n in gone]
    names = [n for n in names if n not in gone]
    if not names:
        return
    todo = list(dict.fromkeys(["atlas", *names]))
    for number, name in enumerate(todo, 1):
        print(f"[{number} of {len(todo)}] {name}", flush=True)
        try:
            bundle = bundles / f"chrprfmech_{name}base-001"
            row = convert_bundle(bundle, name, conv, dump)
            if name in names:
                rows.append(row)
        except FileNotFoundError as exc:   # the player has another DLC than the one with this mech
            report.append(("bt", name, LEFT, BT_LEFT_OUT) if name in BT_DLC_ONLY else ("bt", name, "FAIL", str(exc)))
        except Exception as exc:
            report.append(("bt", name, "FAIL", str(exc)))
    if all(("bt", n, LEFT, BT_LEFT_OUT) in report for n in names):
        return
    if not rows or not (conv / "atlas.glb").is_file():
        raise RuntimeError("No BT models converted, or Atlas reference missing")
    # All converted mechs build as one pack; if that fails, each is built alone, so one broken mech never stops the others.
    groups, built = [rows], {}
    while groups:
        group = groups.pop(0)
        step = work / ("build" if group is rows else f"build-{group[0]['btname']}")
        step.mkdir()
        try:
            publish_bt(game, install, step, env, group, conv, tex, dump)
            built.update((row["btname"], step / "build.log") for row in group)
        except Exception as exc:
            if len(group) > 1:
                groups += [[row] for row in group]
            else:
                report.append(("bt", group[0]["btname"], "FAIL", str(exc)))
    for name in names:
        if not any(r[:2] == ("bt", name) for r in report):
            report.append(("bt", name, "PASS", f"log: {built[name]}") if name in built else
                          ("bt", name, "FAIL", "No exported FBX for authored roster entry"))


def publish_bt(game, install, work, env, rows, conv, tex, dump):
    manifest = conv / "conversions_manifest.json"   # build_pack.py reads the mechs to build from --conversions
    manifest.write_text(json.dumps(rows))
    common = ["--manifest", manifest, "--conversions", conv, "--deploy", tex]
    for script, flags in [("gen_mech_package.py", ["--dump", dump]),
                          ("cook_ktx2_textures.py", ["--ktx", env["KTX"], "--keep-tga"])]:
        run([sys.executable, ROOT / "tools/bt2018_import" / script, *common, *flags], work / (script + ".log"), env)
    run([sys.executable, ROOT / "tools/bt2018_import/cook_ao_from_package.py", "--deploy", tex,
         "--dump", dump, "--ktx", env["KTX"]], work / "maps.log", env)
    pack = work / "bt2018_mechs"
    run([sys.executable, ROOT / "tools/bt2018_mechs/build_pack.py", "--install", install,
         "--conversions", conv, "--texture-source", tex, "--bundles", game / LAYOUTS["bt"],
         "--out", pack, "--only", ",".join(row["btname"] for row in rows)], work / "build.log", env)
    validate(pack, dump)
    target = install / "mods/bt2018_mechs"
    from tools.bt2018_mechs.build_pack import recover_dir, swap_dir, target_lock
    with target_lock(target):   # a second importer is refused; recover, merge, stage and swap never interleave
        recover_dir(target)   # an earlier run killed mid-swap left the last good pack as .bak: merge into it, do not drop it
        if target.exists():
            pack = merge_bt_pack(pack, target)
        stage = target.parent / f".{target.name}.new-{os.getpid()}"
        try:
            shutil.copytree(pack, stage)
            swap_dir(stage, target)
        except BaseException:
            shutil.rmtree(stage, ignore_errors=True)
            raise


KEEP_LOG_FOLDERS = 5
LOG_MARKER = "made-by-import_mechs.txt"


def keep_failed_logs(report, work, install, games):
    """Copy the logs a FAIL row names out of the work folder, which goes at exit; returns the new folder or None."""
    named = {}
    for number, (kind, name, result, detail) in enumerate(report):
        found = re.search(r"(?:see |log: )(.+\.log)", detail) if result == "FAIL" else None
        if found and Path(found.group(1)).is_file() and Path(found.group(1)).resolve().is_relative_to(work.resolve()):
            named[number] = Path(found.group(1))
    if not named:
        return None
    root = install / "mods/_import_logs"
    stamp = f"{datetime.now():%Y%m%d-%H%M%S}-{'-'.join(games)}"
    folder, extra = root / stamp, 1
    while folder.exists():   # two failed runs in one second
        extra += 1
        folder = root / f"{stamp}-{extra}"
    folder.mkdir(parents=True)
    (folder / LOG_MARKER).write_text("Logs of a failed mech import; the importer prunes the oldest of these folders.\n")
    for number, source in named.items():
        kind, name, result, detail = report[number]
        target = folder / (re.sub(r"[^\w.-]", "_", name) + ".log")
        if target.exists():   # the same mech failed in two games
            target = folder / f"{kind}-{target.name}"
        shutil.copyfile(source, target)
        report[number] = (kind, name, result, detail.replace(str(source), str(target)))
    # By write time, not name: a clock set back must not make the folder just written the oldest.
    ours = sorted((d for d in root.iterdir() if d != folder and (d / LOG_MARKER).is_file()), key=lambda d: d.stat().st_mtime)
    for old in ours[:max(0, len(ours) - KEEP_LOG_FOLDERS + 1)]:
        shutil.rmtree(old, ignore_errors=True)
    return folder


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--install", required=True, type=Path, help="your MC2 game folder (from modkit: ..)")
    for kind in LAYOUTS:
        parser.add_argument("--" + kind, type=Path, help=argparse.SUPPRESS if kind == "clans" else
                            f"your {GAME_NAMES[kind]} game folder (found by itself if left out)")
    parser.add_argument("--only", default="", help="comma-separated mech names, for example atlas")
    parser.add_argument("--paint", choices=("camo", "mw5"), default="camo",
                        help="MechWarrior 5 mechs: camo (every mech in one camouflage palette, the default) or mw5 (each chassis' own colours)")
    parser.add_argument("--cockpits-only", action="store_true",
                        help="add the MW5 cockpits to mechs already imported, without building the mechs again")
    parser.add_argument("--workers", type=int, default=0, help="how many MechWarrior 5 mechs are built at the same time (0, the default: by this PC's cores and free memory)")
    parser.add_argument("--check", action="store_true", help="list what is installed and what is missing, then stop")
    args = parser.parse_args(argv)
    os.environ["PYTHONDONTWRITEBYTECODE"] = "1"
    install = args.install.resolve()
    if not (install / "data").is_dir():
        parser.error("--install must be an existing MC2 install with data/")
    named = {kind: getattr(args, kind) for kind in LAYOUTS if getattr(args, kind)}
    games = {} if named else detect(
        [Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Steam",
         Path(os.environ.get("ProgramFiles", "C:/Program Files")) / "Steam"],
        Path(os.environ.get("ProgramData", "C:/ProgramData")) / "Epic/EpicGamesLauncher/Data/Manifests",
        common_roots(drives()))
    for kind, explicit in named.items():
        if not allowed(explicit) or not (explicit / LAYOUTS[kind]).is_dir():
            parser.error(f"--{kind} must contain {LAYOUTS[kind]}")
        games[kind] = explicit.resolve()
    if args.check:
        return check(games)
    if not games:
        parser.error("No games detected; pass --bt or --mw5 with your game folder")
    work = Path(tempfile.mkdtemp(prefix="mc2-import-mechs-", dir=os.environ.get("TEMP")))
    problem = separation_error(install, work.resolve(), games)
    if problem:
        shutil.rmtree(work, ignore_errors=True)
        parser.error(problem)
    atexit.register(shutil.rmtree, work, ignore_errors=True)  # only the folder this run made
    print(f"Work/logs: {work}", flush=True)
    print("Detected: " + "; ".join(f"{GAME_NAMES[k]} = {v}" for k, v in games.items()), flush=True)
    recipes = [(p, json.loads(p.read_text())) for p in sorted((ROOT / "tools/mw5_mechs/recipes").glob("*.json"))]
    recipes = [(p, r) for p, r in recipes if r.get("schema") == "mw5-mech-recipe/1"]
    # A roster row without weapons needs its reviewed recipe; the modkit leaves out recipes that copy the game's own data.
    roster = json.loads((ROOT / "tools/bt2018_mechs/data/roster.json").read_text())
    bt_names = sorted(n for n, row in roster.items() if not n.startswith("_")
                      and (row[2] or (ROOT / "tools/bt2018_mechs/recipes" / f"{n}.json").is_file()))
    only = {s.strip().lower() for s in args.only.split(",") if s.strip()}
    unknown = only - {r["family"] for _, r in recipes} - set(bt_names)
    if unknown:
        parser.error(f"Unknown recipe names: {sorted(unknown)}")
    offered = {"bt": set(bt_names), "mw5": {r["family"] for _, r in recipes if r.get("game", "mw5") == "mw5"}}
    if only:
        recipes = [(p, r) for p, r in recipes if r["family"] in only]
        bt_names = [n for n in bt_names if n in only]
    else:
        if sys.stdout.isatty():   # a window reads the run's lines: the hint is for a person at a terminal
            print("Every mech is built; a first run is quicker with one: --only atlas", flush=True)
    env, errors = preflight(games, work)
    if "bt" in games and any(e.startswith(KTX_HOW[:40]) for e in errors["bt"]):
        print(KTX_HOW, flush=True)   # before any work: no half-finished mod
        return 2
    report = []
    for kind, game in games.items():
        game_recipes = [(p, r) for p, r in recipes if r.get("game", "mw5") == kind]
        names = bt_names if kind == "bt" else [r["family"] for _, r in game_recipes]
        if not names or (args.cockpits_only and kind != "mw5"):   # cockpits exist for MechWarrior 5 only
            continue
        if errors[kind] and kind == "mw5" and os.name != "nt":
            report.append((kind, "(all)", "SKIP", WINDOWS_ONLY))   # one line, not one per mech
            continue
        dest = work / kind
        dest.mkdir()
        try:
            if errors[kind]:
                raise RuntimeError("; ".join(errors[kind]))
            if kind == "mw5":
                mercs(game, install, dest, env, game_recipes, report, args.paint, args.cockpits_only, max(args.workers, 0))
            elif kind == "clans":
                clans(game, dest, env, game_recipes, report)
            else:
                battletech(game, install, dest, env, names, report)
        except Exception as exc:
            for name in names:
                if not any(r[:2] == (kind, name) for r in report):
                    report.append((kind, name, "FAIL", str(exc)))
    for name in sorted(only - {r[1] for r in report}):
        # A named mech no found game offers still gets its line, so a run never ends silently.
        why = [("bt", "not in this kit's BattleTech list")] if "bt" in games and name in roster else []
        why += [(kind, f"no {GAME_NAMES[kind]} found: pass --{kind} <game folder>") for kind in offered
                if name in offered[kind] and kind not in games]
        report.append((why[0][0] if why else next(iter(games)), name, "FAIL", "; ".join(w for _, w in why) or "not built"))
    try:
        logs = keep_failed_logs(report, work, install, games)
    except OSError as exc:   # the table below is still the player's result
        logs = None
        print(f"The logs of the failed mechs could not be kept: {exc}", flush=True)
    if logs:
        print(f"LOGS {logs}", flush=True)
    print("RESULT  GAME           MECH           DETAIL")
    for kind, name, result, detail in report:
        print(f"{result:<6}  {GAME_NAMES[kind]:<13}  {name:<13}  {detail}", flush=True)
    if any(r[2] == "PASS" for r in report):
        print("Turn the packs on in the game: New Campaign > Game Rules > MODS. They are for your own use: do not share them.")
    if "mw5" in games and not only:
        print("MechWarrior 5 chassis in your game that this kit has no recipe for yet: " + ", ".join(MW5_NO_RECIPE), flush=True)
    return int(any(r[2] == "FAIL" for r in report) or not any(r[2] in ("PASS", LEFT) for r in report))   # only left-out mechs missing is good


if __name__ == "__main__":
    end_with_children()
    sys.exit(main())
