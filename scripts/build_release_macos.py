#!/usr/bin/env python3
"""Cut the Apple Silicon macOS release tarball from the same engine content the Windows and Linux releases ship.

Two steps, because only a Mac has otool, install_name_tool and codesign:

  bundle   (on the Mac)  python3 scripts/build_release_macos.py bundle --install DIR --lib-dir DIR [--lib-dir DIR] \
                              --vulkan-sdk DIR --out RUNTIME_DIR
           Copies mc2, crashpad_handler and the baked shaders from a macOS install, pulls in every non-system dylib they
           need (found under --lib-dir, in order), rewrites the install names to @rpath so nothing points at /opt/homebrew
           or the build machine, thins and bundles the Vulkan loader and the KosmicKrisp ICD, and ad-hoc signs the result.

  package  (any host)    python3 scripts/build_release_macos.py package --runtime RUNTIME_DIR --out DIR \
                              (--zip-dir DIR | --engine-tarball FILE) [--bundle-data]
           Adds the platform-neutral engine content (configs, notices, importer scripts, default mods) from the Windows
           release zips, plus the launcher, INSTALL-MACOS.txt and licences, and writes mc2-macos-arm64-experimental.tar.gz. The shared
           game data zips are unchanged from Windows and Linux.

  app      (on the Mac)  python3 scripts/build_release_macos.py app --tarball mc2-macos-arm64-experimental.tar.gz --out DIR
           Puts the packaged tarball into "MechCommander 2.app" (scripts/macos/launch.sh installs the data and starts the
           game), ad-hoc signs it and writes mc2-macos-arm64.zip: the file a player downloads.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

import safe_rmtree

def _cc_kw(redirected=False):
    """Console-child rule (scripts/console_child.py): no console window from a consoleless parent."""
    try:
        import os as _os, sys as _sys
        from pathlib import Path as _P
        for _d in [_P(__file__).resolve().parent, *_P(__file__).resolve().parents, _P("A:/Games/mc2-maintools")]:  # drive-path: ok PC-only maintools fallback
            if (_d / "scripts" / "console_child.py").is_file():
                _sys.path.insert(0, str(_d / "scripts")); break
        import console_child
        return console_child.child_kwargs(redirected=redirected)
    except Exception:
        return {"creationflags": 0x08000000} if __import__("os").name == "nt" else {}


REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "scripts"))

ENGINE_TARBALL = "mc2-macos-arm64-experimental.tar.gz"
BUNDLE_TARBALL = "mc2-macos-arm64-experimental-bundle.tar.gz"
APP_ZIP = "mc2-macos-arm64.zip"
MINIMUM_MACOS = "26.0"   # the KosmicKrisp driver needs Metal 4
EXECUTABLES = ("mc2", "crashpad_handler", "run-mc2", "install.sh", "apply_update.sh")
MACHO_MAGICS = (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")
SYSTEM_PREFIXES = ("/usr/lib/", "/System/")
# Names that other platforms' engine content carries and a macOS tarball must not.
FOREIGN_NAMES = {"mc2", "crashpad_handler", "run-mc2", "run-editor", "Mission Editor Shell", "INSTALL-LINUX.txt"}
ICD_JSON = ('{\n    "ICD": {\n        "api_version": "1.4.0",\n'
            '        "library_path": "../../lib/libvulkan_kosmickrisp.dylib"\n    },\n'
            '    "file_format_version": "1.0.0"\n}\n')


def project_version() -> str:
    return re.search(r"project\(mc2 VERSION ([\d.]+)", (REPO / "CMakeLists.txt").read_text(encoding="utf-8")).group(1)


def stage_installer(stage: Path, zip_order: list[str]) -> None:
    """install.sh and PACKAGE.txt, which names the update zip this program belongs to (Linux and macOS)."""
    updates = [name.removesuffix(".zip") for name in zip_order if "update" in name] or [f"mc2-update-{project_version()}"]
    digest = hashlib.sha256((stage / "mc2").read_bytes()).hexdigest()
    (stage / "PACKAGE.txt").write_bytes(f"version={project_version()}\nupdate={updates[-1]}\nmc2={digest}\n".encode())
    script = (REPO / "scripts" / "unix" / "install.sh").read_bytes().replace(b"\r\n", b"\n")
    (stage / "install.sh").write_bytes(script)
    (stage / "apply_update.sh").write_bytes((REPO / "scripts" / "unix" / "apply_update.sh").read_bytes().replace(b"\r\n", b"\n"))


# Windows-only engine zip members: binaries, runtime DLLs, launchers and the Windows player guides.
WINDOWS_ONLY_SUFFIXES = (".exe", ".dll", ".bat", ".pdb")
WINDOWS_ONLY_NAMES = {"INSTALL.txt", "RELEASE_README.md", "READ ME FIRST.txt"}


# The three default packs that ship with the engine; every other mods/ tree (the Magic Expansion campaign) is campaign data.
ENGINE_MODS = ("mods/magic-brain-1.45/", "mods/magic-ballistic-weapons/", "mods/magic-gamesys-tweaks/")
SPV_MANIFEST = "shaders/vulkan/SPV-MANIFEST.txt"
SHORE_FOAM_BYTES = 1048576


def is_data(name: str) -> bool:
    """Game data that every platform shares; only the three default engine packs under mods/ ship with the engine."""
    return name.startswith(("data/", "paks/", "art/")) or (name.startswith("mods/") and not name.startswith(ENGINE_MODS))


def stage_shore_foam(stage: Path) -> None:
    """shaders/shore_foam.rgba (the water's foam texture, read loose) and its PROVENANCE, from the repository."""
    foam = REPO / "shaders" / "shore_foam.rgba"
    if not foam.is_file() or foam.stat().st_size != SHORE_FOAM_BYTES:
        raise SystemExit(f"[macos-release] {foam} must hold exactly {SHORE_FOAM_BYTES} bytes")
    (stage / "shaders").mkdir(parents=True, exist_ok=True)
    shutil.copyfile(foam, stage / "shaders" / "shore_foam.rgba")
    shutil.copyfile(REPO / "shaders" / "PROVENANCE", stage / "shaders" / "PROVENANCE")


def required_shaders(zip_dir: Path | None, runtime: Path) -> list[str]:
    """The .spv names of the newest release SPV-MANIFEST.txt (the zips', else the one the runtime carries); none found fails closed."""
    import test_release_zip_install as zip_install
    for archive in sorted(zip_dir.glob("*.zip"), reverse=True) if zip_dir else []:
        with zipfile.ZipFile(archive) as package:
            if SPV_MANIFEST in package.namelist():
                return sorted(zip_install.parse_spv_manifest(package.read(SPV_MANIFEST).decode("utf-8")))
    if (runtime / SPV_MANIFEST).is_file():
        return sorted(zip_install.parse_spv_manifest((runtime / SPV_MANIFEST).read_text(encoding="utf-8")))
    raise SystemExit(f"[macos-release] no {SPV_MANIFEST} in the release zips or the runtime directory")


def engine_skip(name: str) -> bool:
    return (name.lower().endswith(WINDOWS_ONLY_SUFFIXES) or name in WINDOWS_ONLY_NAMES or name.startswith("shaders/")
            or name.startswith("modkit/python/")             # the Windows Python of the modkit: no use here
            or name.rsplit("/", 1)[-1] == ".gitattributes")  # repo metadata the 0.1.2 base zip carried by mistake


def zip_names(archive: Path) -> list[str]:
    with zipfile.ZipFile(archive) as package:
        return [m.filename.replace("\\", "/") for m in package.infolist() if not m.is_dir()]


def data_zips(zip_dir: Path | None) -> list[Path]:
    return sorted((z for z in zip_dir.glob("*.zip") if any(is_data(n) for n in zip_names(z))), key=lambda z: z.name) if zip_dir else []


def copy_zip(archive: Path, stage: Path, skip) -> int:
    import release_asset_guard
    count = 0
    with zipfile.ZipFile(archive) as package:
        for member in package.infolist():
            name = member.filename.replace("\\", "/")
            if member.is_dir() or skip(name):
                continue
            if release_asset_guard._unsafe(name):
                raise SystemExit(f"[macos-release] unsafe archive path {name} in {archive.name}")
            target = stage / name
            target.parent.mkdir(parents=True, exist_ok=True)
            with package.open(member) as source, target.open("wb") as sink:
                shutil.copyfileobj(source, sink, 1 << 20)
            count += 1
    return count


# ---------------------------------------------------------------------------------------------- bundle (Mac only)

def run(*cmd: str) -> str:
    # background-launch: allow macOS-only bundler (otool/install_name_tool/codesign); no Windows console or game is involved
    return subprocess.run(cmd, check=True, capture_output=True, text=True, **_cc_kw(True)).stdout


def is_system(dep: str) -> bool:
    return dep.startswith(SYSTEM_PREFIXES)


def deps_of(path: Path) -> list[str]:
    """Install names a Mach-O file loads (its own id excluded)."""
    lines = run("otool", "-L", str(path)).splitlines()[1:]
    names = [line.strip().split(" (")[0] for line in lines]
    own = run("otool", "-D", str(path)).splitlines()
    return [n for n in names if not (len(own) > 1 and n == own[1].strip())]


def rpaths_of(path: Path) -> list[str]:
    out, found = run("otool", "-l", str(path)).splitlines(), []
    for index, line in enumerate(out):
        if line.strip() == "cmd LC_RPATH":
            found.append(out[index + 2].strip().split(" (offset")[0].removeprefix("path "))
    return found


def find_lib(dep: str, lib_dirs: list[Path]) -> Path:
    leaf = dep.rsplit("/", 1)[-1]
    for directory in lib_dirs:
        candidate = directory / leaf
        if candidate.exists():
            return candidate.resolve()
    raise SystemExit(f"[macos-release] cannot find {dep} in {[str(d) for d in lib_dirs]}")


def leaks(path: Path) -> list[str]:
    """Load commands that still name a machine-specific location."""
    bad = [d for d in deps_of(path) if not (is_system(d) or d.startswith(("@rpath/", "@loader_path/", "@executable_path/")))]
    bad += [r for r in rpaths_of(path) if not r.startswith(("@loader_path", "@executable_path"))]
    return bad


def retarget(path: Path, is_exe: bool, lib_dirs: list[Path], lib_out: Path, queue: list[Path]) -> None:
    for dep in deps_of(path):
        if is_system(dep):
            continue
        leaf = dep.rsplit("/", 1)[-1]
        target = lib_out / leaf
        if not target.exists():
            shutil.copyfile(find_lib(dep, lib_dirs), target)
            target.chmod(0o755)
            queue.append(target)
        if dep != f"@rpath/{leaf}":
            run("install_name_tool", "-change", dep, f"@rpath/{leaf}", str(path))
    for rpath in rpaths_of(path):
        if not rpath.startswith(("@loader_path", "@executable_path")):
            run("install_name_tool", "-delete_rpath", rpath, str(path))
    wanted = "@executable_path/lib" if is_exe else "@loader_path"
    if wanted not in rpaths_of(path):
        run("install_name_tool", "-add_rpath", wanted, str(path))
    if not is_exe:
        run("install_name_tool", "-id", f"@rpath/{path.name}", str(path))


def bundle(args: argparse.Namespace) -> int:
    if sys.platform != "darwin":
        raise SystemExit("[macos-release] bundle needs a Mac (otool, install_name_tool, codesign)")
    out: Path = args.out
    if out.exists():
        try:
            safe_rmtree.safe_rmtree(out, force=args.force)
        except safe_rmtree.RefusedDelete as e:
            raise SystemExit(f"[macos-release] {e}")
    lib_out = out / "lib"
    lib_out.mkdir(parents=True)
    safe_rmtree.mark(out)
    lib_dirs = [d.resolve() for d in args.lib_dir]
    for name in ("mc2", "crashpad_handler"):
        source = args.install / name
        if not source.is_file():
            raise SystemExit(f"[macos-release] missing {source}")
        shutil.copyfile(source, out / name)
        (out / name).chmod(0o755)
        run("lipo", str(out / name), "-verify_arch", "arm64")
    spirv = sorted((args.install / "shaders" / "vulkan").glob("*.spv"))
    if not spirv or any(item.stat().st_size == 0 for item in spirv):
        raise SystemExit(f"[macos-release] missing baked Vulkan SPIR-V in {args.install / 'shaders' / 'vulkan'}")
    (out / "shaders" / "vulkan").mkdir(parents=True)
    for item in [*spirv, *(args.install / "shaders" / "vulkan").glob("SPV-MANIFEST.txt")]:   # the manifest rides along when the install has one
        shutil.copyfile(item, out / "shaders" / "vulkan" / item.name)
    # Vulkan loader (thinned: the SDK ships a universal binary) and the KosmicKrisp driver it will find through the ICD file.
    sdk_lib = args.vulkan_sdk / "lib"
    loader = lib_out / "libvulkan.1.dylib"
    run("lipo", str((sdk_lib / "libvulkan.1.dylib").resolve()), "-thin", "arm64", "-output", str(loader))
    shutil.copyfile((sdk_lib / "libvulkan_kosmickrisp.dylib").resolve(), lib_out / "libvulkan_kosmickrisp.dylib")
    (out / "vulkan" / "icd.d").mkdir(parents=True)
    (out / "vulkan" / "icd.d" / "libkosmickrisp_icd.json").write_text(ICD_JSON, encoding="utf-8")
    queue = [out / "mc2", out / "crashpad_handler", loader, lib_out / "libvulkan_kosmickrisp.dylib"]
    exes = {out / "mc2", out / "crashpad_handler"}
    while queue:
        item = queue.pop()
        retarget(item, item in exes, lib_dirs, lib_out, queue)
    everything = sorted(exes) + sorted(lib_out.glob("*.dylib"))
    problems = [f"{p.relative_to(out)}: {leak}" for p in everything for leak in leaks(p)]
    for item in everything:
        run("codesign", "--force", "--sign", "-", str(item))
    if problems:
        print("\n".join(f"[macos-release] machine-specific load command: {p}" for p in problems))
        return 1
    print(f"[macos-release] bundled {len(list(lib_out.glob('*.dylib')))} dylibs into {out}; no machine-specific load commands")
    return 0


# ----------------------------------------------------------------------------------------------- package (any host)

def reproducible_tar(stage: Path, out: Path) -> list[tuple[str, int, str]]:
    import gzip
    rows = []
    epoch = int(os.environ.get("SOURCE_DATE_EPOCH", "1767225600"))
    with out.open("wb") as raw, gzip.GzipFile(fileobj=raw, mode="wb", compresslevel=1, mtime=epoch) as zipped, \
            tarfile.open(fileobj=zipped, mode="w", format=tarfile.PAX_FORMAT) as archive:
        for item in sorted(stage.rglob("*")):
            name = item.relative_to(stage).as_posix()
            info = archive.gettarinfo(str(item), arcname=name)
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            info.mtime = epoch
            executable = name in EXECUTABLES or name.endswith(".dylib")
            info.mode = 0o755 if item.is_dir() or executable else 0o644
            if item.is_dir():
                archive.addfile(info)
                continue
            digest = hashlib.sha256()
            with item.open("rb") as stream:
                while chunk := stream.read(1 << 20):
                    digest.update(chunk)
            with item.open("rb") as stream:
                archive.addfile(info, stream)
            rows.append((name, info.size, digest.hexdigest()))
    return rows


def copy_engine_tarball(archive: Path, stage: Path) -> int:
    """Engine-owned files of an existing platform tarball (the Linux release), minus that platform's binaries and shaders."""
    import release_asset_guard
    count = 0
    with tarfile.open(archive, "r|*") as source:
        for member in source:
            name = member.name.replace("\\", "/").removeprefix("./")
            if not member.isfile() or name in FOREIGN_NAMES or name.startswith("shaders/") or is_data(name):
                continue
            if (name.startswith("lib/") and ".so" in name) or name == "licenses/FFmpeg-Linux.txt":
                continue                                   # Linux libraries and their notice stay out of the Mac app
            if release_asset_guard._unsafe(name):
                raise SystemExit(f"[macos-release] unsafe archive path {name} in {archive.name}")
            target = stage / name
            if not target.resolve().is_relative_to(stage.resolve()):
                raise SystemExit(f"[macos-release] archive path {name} in {archive.name} resolves outside the staging directory")
            target.parent.mkdir(parents=True, exist_ok=True)
            with source.extractfile(member) as stream, target.open("wb") as sink:
                shutil.copyfileobj(stream, sink, 1 << 20)
            count += 1
    return count


def package(args: argparse.Namespace) -> int:
    import release_asset_guard
    runtime: Path = args.runtime
    for required in ("mc2", "crashpad_handler", "lib", "vulkan/icd.d/libkosmickrisp_icd.json", "shaders/vulkan"):
        if not (runtime / required).exists():
            raise SystemExit(f"[macos-release] runtime directory lacks {required}; run the bundle step on the Mac first")
    for dylib in ("libvulkan.1.dylib", "libvulkan_kosmickrisp.dylib"):   # the loader and the driver that icd.d names: without them the game cannot start
        if not (runtime / "lib" / dylib).is_file():
            raise SystemExit(f"[macos-release] runtime directory lacks lib/{dylib}; run the bundle step on the Mac first")
    names = required_shaders(args.zip_dir, runtime)
    bad = [n for n in names if not (runtime / "shaders" / "vulkan" / n).is_file() or (runtime / "shaders" / "vulkan" / n).stat().st_size == 0]
    if not names or bad:
        raise SystemExit(f"[macos-release] runtime SPIR-V is incomplete: {len(bad)} missing or empty ({', '.join(bad[:5])})")
    for path in [runtime / "mc2", runtime / "crashpad_handler", *(runtime / "lib").glob("*.dylib")]:
        if path.read_bytes()[:4] not in MACHO_MAGICS:
            raise SystemExit(f"[macos-release] {path} is not a Mach-O image")
    args.out.mkdir(parents=True, exist_ok=True)
    name = BUNDLE_TARBALL if args.bundle_data else ENGINE_TARBALL
    with tempfile.TemporaryDirectory(prefix="mc2-macos-release-") as scratch:
        stage = Path(scratch)
        if args.engine_tarball:
            copy_engine_tarball(args.engine_tarball, stage)
        else:
            zips = sorted(args.zip_dir.glob("*.zip"))
            if not any("mc2.exe" in zip_names(z) for z in zips):
                raise SystemExit(f"[macos-release] no release zip with the engine (mc2.exe) in {args.zip_dir}")
            for archive in zips:
                copy_zip(archive, stage, lambda n: engine_skip(n) or is_data(n))
        shutil.copytree(runtime, stage, dirs_exist_ok=True)
        stage_shore_foam(stage)
        shutil.copyfile(REPO / "scripts" / "run-mc2-macos.sh", stage / "run-mc2")
        for notice in ("CREDITS.txt", "EULA.txt", "LICENSE", "LICENSES.md", "microsoft-files.txt", "THIRD_PARTY_NOTICES.md", "THIRD_PARTY_NOTICES.txt"):
            shutil.copyfile(REPO / notice if notice == "LICENSE" else REPO / "release" / "notices" / notice, stage / notice)
        shutil.copytree(REPO / "release" / "licenses", stage / "licenses", dirs_exist_ok=True)
        if args.bundle_data:
            for archive in data_zips(args.zip_dir):
                copy_zip(archive, stage, lambda n: not is_data(n))
        zip_order = [z.name for z in data_zips(args.zip_dir)] if args.zip_dir else []
        stage_installer(stage, zip_order)
        data = ("\n".join(f"   unzip -o {z} 'data/*' 'paks/*' 'mods/*' 'art/*'" for z in zip_order)
                if zip_order else "   unzip -o <each shared data zip> 'data/*' 'paks/*' 'mods/*' 'art/*'")
        where = ("This tarball already contains the game data; skip step 2." if args.bundle_data else
                 "Extract the shared data archives, in this order, into the same folder\n   (unzip's 'filename not matched' warnings are normal: not every archive has every folder):\n" + data)
        template = (REPO / "release" / "INSTALL-MACOS.txt").read_text(encoding="utf-8")
        (stage / "INSTALL-MACOS.txt").write_text(template.replace("@DATA_STEP@", where).replace("@VERSION@", project_version()), encoding="utf-8")
        rows = reproducible_tar(stage, args.out / name)
    tarball = args.out / name
    manifest = args.out / (name + ".manifest.txt")
    manifest.write_text("".join(f"{digest}  {size:>12}  {path}\n" for path, size, digest in rows), encoding="utf-8")
    violations = release_asset_guard.scan(tarball, extra_executables=())
    for violation in violations:
        print(f"[macos-release] guard: {violation}")
    if violations:
        return 1
    print(f"[macos-release] guard PASS {name} ({tarball.stat().st_size} bytes, {len(rows)} files)")
    print(f"[macos-release] manifest {manifest}")
    return 0


# ----------------------------------------------------------------------------------------------- app (Mac only)

def app(args: argparse.Namespace) -> int:
    if sys.platform != "darwin":
        raise SystemExit("[macos-release] app needs a Mac (cc, codesign, ditto)")
    args.out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mc2-macos-app-", dir=args.out) as scratch:
        root = Path(scratch) / "MechCommander 2"
        bundle_dir = root / "MechCommander 2.app"
        resources = bundle_dir / "Contents" / "Resources"
        engine = resources / "engine"
        engine.mkdir(parents=True)
        (bundle_dir / "Contents" / "MacOS").mkdir()
        with tarfile.open(args.tarball) as archive:   # our own, guard-checked tarball
            archive.extractall(engine, filter="data")
        shutil.copyfile(engine / "INSTALL-MACOS.txt", root / "READ ME FIRST.txt")
        (resources / "launch.sh").write_bytes((REPO / "scripts" / "macos" / "launch.sh").read_bytes().replace(b"\r\n", b"\n"))
        icon = (REPO / "res" / "icons" / "mc2.png").read_bytes()   # 256 x 256: the icns entry ic08 holds it as it is
        (resources / "mc2.icns").write_bytes(b"icns" + struct.pack(">I", len(icon) + 16) + b"ic08" + struct.pack(">I", len(icon) + 8) + icon)
        version = project_version()
        with (bundle_dir / "Contents" / "Info.plist").open("wb") as sink:
            plistlib.dump({"CFBundleExecutable": "launcher", "CFBundleIdentifier": "io.github.thranduilsring.mc2remastered",
                           "CFBundleName": "MechCommander 2", "CFBundlePackageType": "APPL", "CFBundleIconFile": "mc2",
                           "CFBundleShortVersionString": version, "CFBundleVersion": version,
                           "LSMinimumSystemVersion": MINIMUM_MACOS, "LSArchitecturePriority": ["arm64"],
                           "LSApplicationCategoryType": "public.app-category.strategy-games", "NSHighResolutionCapable": True}, sink)
        run("cc", "-O2", "-arch", "arm64", f"-mmacosx-version-min={MINIMUM_MACOS}", "-o",
            str(bundle_dir / "Contents" / "MacOS" / "launcher"), str(REPO / "scripts" / "macos" / "launcher.c"))
        for item in [*(engine / "lib").glob("*.dylib"), engine / "crashpad_handler", engine / "mc2"]:
            run("codesign", "--verify", "--strict", str(item))   # signed by the bundle step
        run("codesign", "--force", "--sign", "-", str(bundle_dir))
        run("codesign", "--verify", "--deep", "--strict", str(bundle_dir))
        partial = args.out / (".partial-" + APP_ZIP)
        partial.unlink(missing_ok=True)
        run("ditto", "-c", "-k", "--norsrc", "--noextattr", "--keepParent", str(root), str(partial))
        os.replace(partial, args.out / APP_ZIP)
    print(f"[macos-release] {APP_ZIP} ({(args.out / APP_ZIP).stat().st_size} bytes), signature verified (ad hoc, not notarised)")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="step", required=True)
    b = sub.add_parser("bundle")
    b.add_argument("--install", type=Path, required=True, help="macOS install holding mc2, crashpad_handler and shaders/vulkan")
    b.add_argument("--lib-dir", type=Path, action="append", required=True, help="where to find the non-system dylibs (searched in order)")
    b.add_argument("--vulkan-sdk", type=Path, required=True, help="LunarG SDK macOS directory (lib/libvulkan.1.dylib, KosmicKrisp)")
    b.add_argument("--out", type=Path, required=True)
    b.add_argument("--force", action="store_true", help="delete a non-empty --out that this tool did not create")
    p = sub.add_parser("package")
    p.add_argument("--runtime", type=Path, required=True, help="the bundle step's output")
    source = p.add_mutually_exclusive_group(required=True)
    source.add_argument("--zip-dir", type=Path, help="the Windows release zips (the shared paks and campaigns)")
    source.add_argument("--engine-tarball", type=Path, help="an existing Linux tarball to take the engine-owned content from")
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--bundle-data", action="store_true", help="also unpack every shared data zip (needs --zip-dir)")
    a = sub.add_parser("app")
    a.add_argument("--tarball", type=Path, required=True, help="the package step's output")
    a.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.step == "package" and args.bundle_data and not args.zip_dir:
        parser.error("--bundle-data needs --zip-dir")
    return {"bundle": bundle, "package": package, "app": app}[args.step](args)


if __name__ == "__main__":
    raise SystemExit(main())
