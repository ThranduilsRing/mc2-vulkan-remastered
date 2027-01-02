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
import contextlib
from datetime import datetime
import fnmatch
import hashlib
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
PACKS = {"mw5": "mw5_mechs", "bt": "bt2018_mechs"}
LOCK_WAIT = 600   # seconds a second import waits while another one uses the installed pack
STATE = "import-state.json"   # in the MW5 pack: what each mech was built from and the SHA-256 of every file the importer put there
SET_ASIDE = {}   # folder -> the files this run copied there because they were not as the importer had written them
# What a built MW5 mech depends on besides its recipe (files below ROOT); a unit test follows the imports of make_mech.py through this list.
TOOL_SOURCES = ("tools/import_mechs.py", "scripts/console_child.py", "tools/assets/common.py", "tools/mc2x_import/fst.py", "tools/bt2018_import/cook_ktx2_textures.py",
                *(f"tools/bt2018_mechs/{n}" for n in ("btjson.py", "compile.py", "glb_guard.py", "render_icons.py", "data/roster.json")),
                "tools/mw5_kit/extract/*.*", "tools/mw5_mechs/*.py", "tools/mw5_mechs/*.json")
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


def tool(name, env, candidates, shipped=()):
    """The program the release carries (modkit/bin) first, then the PC: the variable `env`, PATH, the usual places."""
    for value in [*map(str, shipped), os.environ.get(env, ""), shutil.which(name) or "", *map(str, candidates)]:
        if value and allowed(Path(value)) and Path(value).is_file():
            return str(Path(value).resolve())
    return None


CHILDREN, STOPPED, STARTING = set(), threading.Event(), threading.Lock()
WORK = "mc2-import-mechs-"   # the temp folder of one run, with our marker in it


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


def remove_dead_work():
    """Remove the temp folders of killed runs: only those with our marker and a process that is gone."""
    from tools.bt2018_mechs.build_pack import process_alive, stage_owner
    for folder in Path(os.environ.get("TEMP") or tempfile.gettempdir()).glob(WORK + "*"):
        if not folder.is_symlink() and (pid := stage_owner(folder, WORK)) and not process_alive(pid):
            shutil.rmtree(folder, ignore_errors=True)


def end_with_children():
    """Windows (the importer is offered there only) ends every program this run started when the run itself ends, however it ends: a kill of the tree alone can miss a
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


SHIPPED = ROOT / "bin"   # the programs the release carries: ktx, UE Viewer, the self-contained Mw5Extract


def missing_program(name):
    return f"{name} comes with the release in its modkit folder and was not found there. Download the release again and unpack it completely."


WINDOWS = os.name == "nt"   # only the Windows release carries the programs and its own Python; other systems keep the install hints


def ktx_how():
    if WINDOWS:
        return ("The texture packer (ktx, KTX-Software 4.4 or newer) that comes with the release was not found or does not run. "
                "Download the release again and unpack it completely, then start the import again. "
                "Nothing was imported and your game is unchanged.")
    return ("You need the free program KTX-Software (version 4.4 or newer) from Khronos: "
            "https://github.com/KhronosGroup/KTX-Software/releases/tag/v4.4.2 , then start the import again. "
            "Nothing was imported and your game is unchanged.")


KTX_FOLDERS = [SHIPPED / "ktx.exe"] + [Path(os.environ[v]) / sub / "KTX-Software/bin/ktx.exe" for v, sub in
               (("ProgramFiles", ""), ("ProgramFiles(x86)", ""), ("LOCALAPPDATA", "Programs")) if os.environ.get(v)]   # the installer's usual places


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
    exe = tool("ktx", "KTX", KTX_FOLDERS[1:], KTX_FOLDERS[:1])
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
             f"Start the import with the release's own Python: modkit/python/python.exe tools/import_mechs.py ... ; this one is {platform.python_version()}"
             if WINDOWS else f"Install Python 3.14 from https://www.python.org/downloads/ ; this is {platform.python_version()}")]
    rows += [(f"Python package {pip_name}", kinds, importlib.util.find_spec(module) and "installed",
              f"{pip_name} is part of the release's own Python (modkit/python); start the import with it" if WINDOWS
              else f"Install Python dependency: {pip} {pip_name}")
             for module, pip_name in [("numpy", "numpy"), ("scipy", "scipy"), ("PIL", "Pillow"), ("pygltflib", "pygltflib")]]
    if "bt" in kinds:
        unitypy, pin = unitypy_version()
        rows.append((f"Python package UnityPy {pin}", ("bt",), unitypy == pin and "installed",
                     (f"UnityPy {pin} is part of the release's own Python (modkit/python); start the import with it" if WINDOWS else
                      f"Install bundle reader: {pip} -r {subprocess.list2cmdline([str(ROOT / 'tools/bt2018_import/requirements.txt')])}")
                     + (f" (this Python has UnityPy {unitypy})" if unitypy else "")))
    ktx, ktx_version = ktx_tool()
    rows.append(("KTX-Software 4.4+ (ktx)", kinds, ktx, ktx_how() + (f" (this ktx is {ktx_version})" if ktx_version else "")))
    if unreal and os.name != "nt":
        rows.append((WINDOWS_ONLY, unreal, None, WINDOWS_ONLY))
    elif "mw5" in kinds:
        rows.append(("UE Viewer (umodel_64)", ("mw5",),
                     tool("umodel_64", "UMODEL", [Path.home() / "Downloads/umodel_win32/umodel_64.exe"], [SHIPPED / "umodel_64.exe"]),
                     missing_program("UE Viewer (umodel_64.exe)")))
    if unreal and os.name == "nt":
        shipped = SHIPPED / "Mw5Extract/Mw5Extract.exe"   # self-contained: no .NET on the PC; a source checkout builds it with the SDK
        rows.append(("Mw5Extract", unreal, (str(shipped) if shipped.is_file() else None) or dotnet_sdk(), missing_program("Mw5Extract")))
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
    ready = "python/python.exe tools/import_mechs.py" if WINDOWS else "py -3 tools/import_mechs.py"
    print(f"Ready: import with  {ready} --install .. --only atlas" if not blocked else
          "Not ready: what is MISSING belongs to the release; download and unpack it again, then run --check again" if WINDOWS else
          "Not ready: install what is MISSING for your game, then run --check again")
    return int(blocked)


def preflight(games, work):
    """Report actionable prerequisites by game so one failure cannot mask another."""
    errors = {kind: [] for kind in games}
    env = os.environ.copy()
    env.update(TEMP=str(work), TMP=str(work), DOTNET_CLI_HOME=str(work / "dotnet-home"),
               NUGET_PACKAGES=str(work / "nuget"), PYTHONDONTWRITEBYTECODE="1",
               DOTNET_ADD_GLOBAL_TOOLS_TO_PATH="false")   # else dotnet writes its temp tools dir into the player's user PATH at every import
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
                issues.append(ktx_how())
    if found.get("UE Viewer (umodel_64)"):
        env["UMODEL"] = found["UE Viewer (umodel_64)"]
    if any(kind in games for kind in ("mw5", "clans")):
        if found.get("Mw5Extract") and Path(found["Mw5Extract"]).name.lower() == "mw5extract.exe":
            env["MW5_EXTRACT_DLL"] = found["Mw5Extract"]   # the program itself, not a dll for dotnet (make_mech.extractor)
        elif found.get("Mw5Extract"):
            try:
                run(["dotnet", "build", ROOT / "tools/mw5_kit/extract/Mw5Extract.csproj", "-c", "Release",
                     "--artifacts-path", work / "dotnet", "-p:RestoreLockedMode=true"],   # restore the shipped lock file; never rewrite it in the kit
                    work / "dotnet.log", env)
                env["MW5_EXTRACT_DLL"] = str(work / "dotnet/bin/Mw5Extract/release/Mw5Extract.dll")
            except (OSError, RuntimeError) as exc:
                for kind in ("mw5", "clans"):
                    if kind in errors:
                        errors[kind].append(f"Mw5Extract build failed ({exc}); the .NET 8 SDK and NuGet restore are needed to build it from source")
    return env, errors


def extract(env, game, kind, request, out, work):
    req = work / "request.json"
    req.write_text(json.dumps(request), encoding="utf-8")
    dll = env["MW5_EXTRACT_DLL"]
    cmd = ([dll] if dll.lower().endswith(".exe") else ["dotnet", dll]) + ["--install", game, "--paks", game / LAYOUTS[kind],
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
    except FileExistsError:   # a copy would write through the link that is there
        raise
    except OSError:
        shutil.copy2(source, dest)


def can_link(folder):
    """True when the drive of `folder` makes hard links: without them every place would be a full copy of the game's data."""
    one, two = folder / "link-probe-1", folder / "link-probe-2"
    try:
        one.write_bytes(b"")
        os.link(one, two)
        return True
    except OSError:
        return False
    finally:
        one.unlink(missing_ok=True)
        two.unlink(missing_ok=True)


def base_install(install, stage):
    """Builders read base data here and write only mods; hardlinks avoid copying bytes."""
    shutil.copytree(install / "data", stage / "data", copy_function=link_or_copy)
    for path in install.glob("*.fst"):
        link_or_copy(path, stage / path.name)
    if (install / "paks/stock.mc2pak").is_file():   # a released game: its stock data is only here
        (stage / "paks").mkdir()
        link_or_copy(install / "paks/stock.mc2pak", stage / "paks/stock.mc2pak")


def mark_own_files(mod_json):
    """Every pack built from a player's own game carries the own_files mark: the game never sends it on."""
    mod = json.loads(mod_json.read_text(encoding="utf-8"))
    name = mod.get("name", "").replace(" (personal use)", "")
    if "own_files" not in mod.setdefault("capabilities", []) or name != mod.get("name", ""):
        mod["name"] = name
        mod["capabilities"] = sorted({*mod["capabilities"], "own_files"})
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
    if only is None or "mod.json" in only:
        mark_own_files(pack / "mod.json")
    if broken:
        raise RuntimeError(f"pack GLB check: {broken}")
    packages = [rel.rsplit("/", 1)[-1] for rel in sorted(only or ()) if rel.endswith(".package.json")]
    if only is not None and not packages:   # a cockpit alone brings no package file
        return
    run([sys.executable, ROOT / "tools/bt2018_import/check_mech_packages.py", "--deploy", pack / "data/tgl",
         "--dump", dump or pack, *(["--only", ",".join(packages)] if packages else [])], log or pack.parent / "validate.log")


@contextlib.contextmanager
def installed_pack(target):
    """The only way to an installed pack: one process at a time (a second import waits), and a pack that a killed run left as .bak is put
    back before anything looks."""
    from tools.bt2018_mechs.build_pack import recover_dir, target_lock
    with target_lock(target, LOCK_WAIT, STOPPED.wait):
        recover_dir(target)
        yield


def file_digests(folder, names, unreadable_ok=False):
    """{relative path: SHA-256} of the files in `names` that are there; None for one that cannot be read, if that is allowed."""
    from tools.bt2018_mechs.build_pack import sha256

    def digest(name):
        try:
            return sha256(folder / name)
        except OSError:
            if not unreadable_ok:
                raise
    names = [n for n in names if (folder / n).is_file()]
    with futures.ThreadPoolExecutor(max(1, min(8, (os.cpu_count() or 1) - 2))) as pool:
        return dict(zip(names, pool.map(digest, names)))


def read_state(target):
    """The pack's list of what the importer made, or None (an older import, or a list that cannot be used): then nothing is known."""
    try:
        state = json.loads((target / STATE).read_text(encoding="utf-8"))
        if state["schema"] == 1 and isinstance(state["others"], dict) and all(
                isinstance(m["files"], dict) and "key" in m and "cockpit" in m for m in state["mechs"].values()):
            return state
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        pass
    return None


def set_aside(target, names):
    """Copy files of the installed pack to mods/_set_aside/<pack>/ before they are replaced; no copy made earlier is overwritten."""
    from tools.bt2018_mechs.build_pack import sha256
    for name in names:
        n = 1
        while True:
            folder = target.parent / "_set_aside" / (target.name + (f"-{n}" if n > 1 else ""))
            if not (folder / name).exists():
                (folder / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(target / name, folder / name)
            elif sha256(folder / name) != sha256(target / name):
                n += 1
                continue
            SET_ASIDE.setdefault(folder, set()).add(name)
            break


def keep_players_files(target, state, fresh):
    """Before a publish: every installed file that `fresh` (the new files' digests) would change is copied away, unless the list has it
    with the digest it has now. Without a list nothing is known to be the importer's."""
    there = [p.relative_to(target).as_posix() for p in target.rglob("*") if p.is_file()]
    new = {name.lower(): digest for name, digest in fresh.items()}
    now = file_digests(target, [name for name in there if name.lower() in new])   # every spelling that the publish drops
    parts = [state["others"], *(m["files"] for m in state["mechs"].values())] if state else []
    known = {name.lower(): digest for part in parts for name, digest in part.items()}
    set_aside(target, [name for name, digest in now.items() if digest not in (new[name.lower()], known.get(name.lower()))])


def new_state(state, fresh, mech, defaults, mod_json):
    """The list after `mech` (family, key, cockpit) is published; None when there is none yet and only a cockpit comes (the body is unknown).
    `others`: mod.json and what a mech no longer has. Only files that an import with this list wrote are in it."""
    if state is None:
        if "mod.json" not in fresh:
            return None
        state = {"schema": 1, "mechs": {}, "others": {}}
    family, key, cockpit = mech
    files = {name: digest for name, digest in fresh.items() if name != "mod.json"}
    old = state["mechs"].get(family, {"key": None, "files": {}})
    if "mod.json" in fresh:
        state["others"].update(old["files"])
        state["others"]["mod.json"], state["mod_json"], state["defaults"] = fresh["mod.json"], mod_json, defaults
    else:   # a cockpit alone: the body stays what it was built from
        key, files = old["key"], {**old["files"], **files}
    state["others"] = {name: digest for name, digest in state["others"].items() if name not in files and name != STATE}
    state["mechs"][family] = {"key": key, "cockpit": cockpit, "files": files}
    return state


def publish_mw5(pack, target, log, mech=None, defaults=""):
    """Merge into a sibling staging dir, validate what is new in it, then swap it in: a full disk or a kill during the copy
    leaves the installed pack as it was (swap_dir keeps a .bak that the next run restores).
    The new files go in first. Then the unchanged ones are shared with the installed pack (hard links) under names that are still free,
    compared without case, so nothing is ever written into a linked file; mod.json and the list, which are rewritten, are copies.
    `mech`: (family, key, cockpit) for the list."""
    from tools.bt2018_mechs.build_pack import new_stage, swap_dir
    with installed_pack(target):
        stage = new_stage(target)
        names = {p.relative_to(pack).as_posix() for p in pack.rglob("*")}
        taken = {name.lower() for name in names}

        def keep(old, new):
            rel = Path(new).relative_to(stage).as_posix().lower()
            if rel not in taken:
                (shutil.copy2 if rel in ("mod.json", STATE) else link_or_copy)(old, new)
        try:
            shutil.copytree(pack, stage, dirs_exist_ok=True)
            if target.exists():
                shutil.copytree(target, stage, dirs_exist_ok=True, copy_function=keep)
            validate(stage, log=log, only=names)
            state, fresh = read_state(target), file_digests(stage, names)
            keep_players_files(target, state, fresh)
            if mech and state is None and (target / STATE).exists():
                set_aside(target, [STATE])   # not a list of ours (or a damaged one)
            state = new_state(state, fresh, mech, defaults, (stage / "mod.json").read_bytes().decode("utf-8")) if mech else None
            if state:
                (stage / STATE).write_text(json.dumps(state, indent=1) + "\n", encoding="utf-8")
            swap_dir(stage, target)
        except BaseException:
            shutil.rmtree(stage, ignore_errors=True)   # after a good swap there is no stage left
            raise


def check_installed(target, log, report):
    """Once per run, after its last publish: every mech in the installed pack, also those of earlier runs. Changes nothing in it."""
    print("Checking all installed MechWarrior 5 mechs", flush=True)
    try:
        with installed_pack(target):
            validate(target, log=log, only={p.relative_to(target).as_posix() for p in target.rglob("*")} - {"mod.json"})
    except Exception as exc:
        report.append(("mw5", "(whole pack)", "FAIL", str(exc)))


def tool_digest(ktx_version):
    """One digest over the bytes of everything a build reads from this kit, and the KTX tool's version text."""
    total = hashlib.sha256(ktx_version.encode())
    for path in sorted({p for pattern in TOOL_SOURCES for p in ROOT.glob(pattern) if p.is_file()}):
        total.update(path.relative_to(ROOT).as_posix().encode() + hashlib.sha256(path.read_bytes()).digest())
    return total.hexdigest()


def source_digest(game, defaults):
    """Name, size and time of every pak (60 GB are not read for this) and the digest of the material defaults."""
    paks = [(p.name, p.stat().st_size, p.stat().st_mtime_ns) for p in sorted((game / LAYOUTS["mw5"]).rglob("*.pak"))]
    return hashlib.sha256(json.dumps([defaults, paks]).encode()).hexdigest()


def stock_digest(install):
    """One digest over the CSVs and INIs of the installed game that the builders read: those in its stock data and the loose ones.
    One that cannot be read counts as new in every run, so no mech is kept on a guess."""
    from tools.mc2x_import import fst
    total = hashlib.sha256()

    def add(name, raw):
        total.update(name.encode() + b"\0" + hashlib.sha256(raw).digest())
    try:
        for name, raw in fst.install_files(str(install), lambda n: n.startswith("data/objects/") and n.endswith(".csv")):
            add("stock " + name, raw)
    except Exception:   # a broken pack, or a Python that cannot unpack it: the builders say what is wrong
        total.update(os.urandom(16))
    for path in sorted([*(install / "data/objects").glob("*.csv"), *(install / "data/tgl").glob("*.ini")]):
        try:
            add(path.relative_to(install).as_posix(), path.read_bytes())
        except OSError:
            total.update(os.urandom(16))
    return total.hexdigest()


def mech_key(recipe, paint, *digests):
    """What a built mech depends on, as one word: the same key means the same bytes. `digests`: the tool's, the source's, the stock data's."""
    return hashlib.sha256("\n".join((json.dumps(recipe, sort_keys=True), paint, *digests)).encode()).hexdigest()


def good_mod_json(raw, state):
    """True when these bytes are the mod.json that the importer recorded, and a JSON object."""
    try:
        return hashlib.sha256(raw).hexdigest() == state["others"].get("mod.json") and isinstance(json.loads(raw), dict)
    except ValueError:
        return False


def installed_mod_json(target):
    try:
        return (target / "mod.json").read_bytes()
    except OSError:
        return b""


def repair_mod_json(target, state):
    """Write a missing, damaged or edited mod.json anew from the list (what was there is set aside), so that no mech is built again for it."""
    text = (state or {}).get("mod_json")
    if not isinstance(text, str) or good_mod_json(installed_mod_json(target), state) or not good_mod_json(text.encode("utf-8"), state):
        return
    try:
        if (target / "mod.json").exists():
            set_aside(target, ["mod.json"])
        handle, new = tempfile.mkstemp(prefix=f".{target.name}.mod.json.", dir=target.parent)   # a new name: no file there is ever truncated
        try:
            with os.fdopen(handle, "wb") as f:
                f.write(text.encode("utf-8"))
            os.replace(new, target / "mod.json")
        except OSError:
            os.unlink(new)
            raise
    except OSError as exc:
        print(f"The mod.json of {target.name} could not be written anew: {exc}", flush=True)


def unchanged(target, state, keys):
    """The families whose key is the recorded one and whose files are all there with their recorded bytes; none without a good mod.json."""
    if not state or not good_mod_json(installed_mod_json(target), state):
        return set()
    same = {family: state["mechs"][family]["files"] for family, key in keys.items() if state["mechs"].get(family, {}).get("key") == key}
    now = file_digests(target, {name for files in same.values() for name in files}, unreadable_ok=True)
    return {family for family, files in same.items() if all(now.get(name) == digest for name, digest in files.items())}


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


def mercs(game, install, work, env, recipes, report, paint="camo", cockpits_only=False, workers=1, rebuild=False):
    """Build the mechs in `workers` places (0: as many as this PC carries) and publish each as it is finished, one at a time. No file
    of the pack is shared by two mechs (mod.json has the same bytes in all), so the order of publishing changes nothing.
    A mech that is installed with the same key and the same bytes is kept (`rebuild`: none is)."""
    env = dict(env, MW5_INSTALL=str(game))
    recipes = [(p, r) for p, r in recipes if r.get("game", "mw5") == "mw5"]
    missing = missing_dlcs(env, game, work, recipes)
    for _, recipe in recipes:
        if left_out(recipe, missing):
            report.append(("mw5", recipe["family"], LEFT, left_out(recipe, missing)))
    recipes = [(p, r) for p, r in recipes if not left_out(r, missing)]
    material_defaults(env, game, work)
    target = install / "mods" / PACKS["mw5"]
    defaults = hashlib.sha256(readable(Path(env.get("MW5_MATERIAL_DEFAULTS", ""))).encode()).hexdigest()
    tools, source = tool_digest(probe(env.get("KTX"), "--version")), source_digest(game, defaults)
    stock = stock_digest(install)
    keys = {r["family"]: mech_key(r, paint, tools, source, stock) for _, r in recipes}
    with installed_pack(target):
        state = read_state(target)
        repair_mod_json(target, state)
        kept = set() if rebuild else unchanged(target, state, keys)
    # A cockpit that was not made is tried again alone, unless this tool has no recipe for it.
    again = {r["family"] for _, r in recipes if r["family"] in kept and state["mechs"][r["family"]]["cockpit"] is not True and "cockpit_interior" in r}
    kept -= again
    report += [("mw5", r["family"], "PASS", "unchanged, kept") for _, r in recipes if r["family"] in kept]
    recipes = [(p, r) for p, r in recipes if r["family"] not in kept]
    if kept:
        print(f"{len(kept)} mechs did not change and are kept", flush=True)
        if not recipes:
            return check_installed(target, work / "validate-all.log", report)
    if workers != 1 and not can_link(work):
        print("The temp folder's drive makes no hard links: the mechs are built one after the other", flush=True)
        workers = 1
    workers = min(workers, len(recipes)) or 1 if workers else worker_count(os.cpu_count() or 1, free_memory(), len(recipes))
    env["MW5_BAKE_THREADS"] = str(max(1, (os.cpu_count() or 1) // workers))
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
        cockpit_alone = cockpits_only or name in again
        try:
            dest.mkdir()
            if pack.exists():   # could not be removed after the mech before
                shutil.rmtree(pack)
            if cockpit_alone:   # the installed pack keeps its mechs; only the cockpit file is added
                with publishing, installed_pack(target):   # between the two renames of a publish the installed pack is not there
                    there = (target / "data/tgl" / f"{recipe['mc2']['stem']}.glb").is_file()
                if not there:
                    raise RuntimeError("not imported yet: run without --cockpits-only first")
                pack.mkdir(parents=True)
            else:
                print(f"{label}: body\n", end="", flush=True)
                run([sys.executable, ROOT / "tools/mw5_mechs/make_mech.py", "--recipe", recipe_path,
                     "--work", dest, "--install", stage, "--paint", paint], dest / "build.log", env)
                validate(pack)
            note = cockpit(recipe_path, recipe, dest, stage, pack, env, install, label)
            no_cockpit = note.startswith("cockpit not made")
            if not (cockpit_alone and no_cockpit):
                with publishing:
                    publish_mw5(pack, target, dest / "publish-validate.log", (name, keys[name], note if no_cockpit else True), defaults)
            if name in again:
                note = "unchanged, kept; " + note
            failed = cockpits_only and no_cockpit   # nothing else was done in this run: say so in the exit code
            note += parts_left_out(dest)   # empty in a cockpits-only run: no body is built there
            rows[number] = ("mw5", name, "FAIL" if failed else "PASS", note)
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
        check_installed(target, work / "validate-all.log", report)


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
    from tools.bt2018_mechs.build_pack import new_stage, swap_dir
    with installed_pack(target):   # an earlier run killed mid-swap left the last good pack as .bak: merge into it, do not drop it
        if target.exists():
            pack = merge_bt_pack(pack, target)
        stage = new_stage(target)
        try:
            shutil.copytree(pack, stage, dirs_exist_ok=True)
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


def mw5_recipes():
    recipes = [(p, json.loads(p.read_text())) for p in sorted((ROOT / "tools/mw5_mechs/recipes").glob("*.json"))]
    return [(p, r) for p, r in recipes if r.get("schema") == "mw5-mech-recipe/1"]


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
    parser.add_argument("--rebuild", action="store_true", help="build the MechWarrior 5 mechs again, also those that did not change")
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
    SET_ASIDE.clear()
    try:
        for name in PACKS.values():   # whatever this run does next, the game has its packs again
            if (install / "mods" / f".{name}.bak").is_dir():
                with installed_pack(install / "mods" / name):
                    pass
    except (OSError, RuntimeError) as exc:
        print(f"The installed mechs could not be put back in place: {exc}", flush=True)
        return 1
    if args.check:
        code, target = check(games), install / "mods" / PACKS["mw5"]
        if "mw5" in games and target.parent.is_dir():
            with installed_pack(target):
                state = read_state(target)
                if state and not good_mod_json(installed_mod_json(target), state):
                    print("The mod.json of your MechWarrior 5 mechs was changed or is damaged: the next import sets it aside and writes it anew")
                elif state:   # the material defaults need the extractor: those of the last import stand for them
                    digests = (tool_digest(probe(ktx_tool()[0], "--version")), source_digest(games["mw5"], state.get("defaults", "")), stock_digest(install))
                    kept = unchanged(target, state, {r["family"]: mech_key(r, args.paint, *digests) for _, r in mw5_recipes()})
                    print(f"MechWarrior 5 mechs that did not change and would be kept: {len(kept)}")
        return code
    if not games:
        parser.error("No games detected; pass --bt or --mw5 with your game folder")
    from tools.bt2018_mechs.build_pack import STAGE_MARKER
    remove_dead_work()
    work = Path(tempfile.mkdtemp(prefix=WORK, dir=os.environ.get("TEMP")))
    (work / STAGE_MARKER).write_text(json.dumps({"pack": WORK, "pid": os.getpid()}), encoding="utf-8")
    problem = separation_error(install, work.resolve(), games)
    if problem:
        shutil.rmtree(work, ignore_errors=True)
        parser.error(problem)
    atexit.register(shutil.rmtree, work, ignore_errors=True)  # only the folder this run made
    print(f"Work/logs: {work}", flush=True)
    print("Detected: " + "; ".join(f"{GAME_NAMES[k]} = {v}" for k, v in games.items()), flush=True)
    recipes = mw5_recipes()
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
    if "bt" in games and any(e.startswith(ktx_how()[:40]) for e in errors["bt"]):
        print(ktx_how(), flush=True)   # before any work: no half-finished mod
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
                mercs(game, install, dest, env, game_recipes, report, args.paint, args.cockpits_only, max(args.workers, 0), args.rebuild)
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
    if "mw5" in games and not only:
        print("MechWarrior 5 chassis in your game that this kit has no recipe for yet: " + ", ".join(MW5_NO_RECIPE), flush=True)
    if any(r[2] == "PASS" for r in report):
        print("Turn the packs on in the game: New Campaign > Game Rules > MODS.", flush=True)
    for folder, names in SET_ASIDE.items():   # the last line: import_game.py hands it on
        print(f"SET ASIDE This import replaced files that were changed or not from it: the old ones ({len(names)} files) are in {folder}", flush=True)
    return int(any(r[2] == "FAIL" for r in report) or not any(r[2] in ("PASS", LEFT) for r in report))   # only left-out mechs missing is good


if __name__ == "__main__":
    end_with_children()
    sys.exit(main())
