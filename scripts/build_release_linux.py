#!/usr/bin/env python3
"""Cut the Linux x86-64 release tarball from the same zips the Windows release ships.

The platform-neutral engine files (configs, examples, importer scripts, notices, assets) come out of
mc2-remastered-engine.zip; the executables and shaders come from a Linux install. The game data zips are shared
with Windows unchanged, so the Linux tarball never forks the paks or the campaign set. Python is needed only to
cut the tarball: the tarball itself plays with the shell launcher alone.

    python3 scripts/build_release_linux.py --zip-dir release_assets --linux-install DIR --out DIR [--editor FILE] [--bundle-data]
"""
from __future__ import annotations

import argparse
import gzip
import hashlib
import os
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "scripts"))
import build_release_macos  # noqa: E402
import release_asset_guard  # noqa: E402
import test_release_zip_install as zip_install  # noqa: E402

ENGINE_TARBALL = "mc2-linux-x86_64.tar.gz"
BUNDLE_TARBALL = "mc2-linux-x86_64-bundle.tar.gz"
# Windows-only engine zip members: binaries, runtime DLLs, launchers and the Windows player guides.
WINDOWS_ONLY_SUFFIXES = (".exe", ".dll", ".bat", ".pdb")
WINDOWS_ONLY_NAMES = {"INSTALL.txt", "RELEASE_README.md", "READ ME FIRST.txt"}
LINUX_EXECUTABLES = ("mc2", "crashpad_handler", "Mission Editor Shell", "run-mc2", "run-editor", "install.sh", "apply_update.sh")
EDITOR_LAUNCHER = '#!/bin/sh\nset -eu\ncd -- "$(dirname -- "$0")"\nexec "./Mission Editor Shell" "$@"\n'
MIN_ELF = b"\x7fELF"


SPV_MANIFEST = "shaders/vulkan/SPV-MANIFEST.txt"
STOCK_PAK = "paks/stock.mc2pak"
MAX_ELF_BYTES = 120 * 1024 * 1024   # a release executable is stripped of debug info (about 30 MB for mc2)
REQUIRED_FFMPEG = ("libavcodec.so.63", "libavformat.so.63", "libavutil.so.61", "libswresample.so.7", "libswscale.so.10")


def missing_ffmpeg(tarball: Path) -> list[str]:
    """The required FFmpeg libraries that the finished archive lacks or carries as something other than an x86-64 ELF."""
    found = set()
    with tarfile.open(tarball, "r:gz") as archive:
        for member in archive:
            if member.isfile() and member.name in {f"lib/{name}" for name in REQUIRED_FFMPEG}:
                head = archive.extractfile(member).read(20)
                if len(head) == 20 and head[:4] == MIN_ELF and head[4] == 2 and head[5] == 1 and head[18:20] == b"\x3e\x00":
                    found.add(member.name[4:])
    return [name for name in REQUIRED_FFMPEG if name not in found]


def is_elf(path: Path) -> bool:
    """An x86-64 Linux executable: ELF magic, class 64, little-endian, e_machine EM_X86_64."""
    with path.open("rb") as stream:
        head = stream.read(20)
    return len(head) == 20 and head[:4] == MIN_ELF and head[4] == 2 and head[5] == 1 and head[18:20] == b"\x3e\x00"


def lf_bytes(data: bytes) -> bytes:
    """Shell scripts and notes ship with LF endings whatever host cuts the tarball."""
    return data.replace(b"\r\n", b"\n")


def expected_shaders(zip_dir: Path) -> list[str]:
    """The .spv names the build produced, from the manifest release zips carry; a missing manifest fails closed."""
    # The newest zip wins (the update zip installs last and replaces the base zips' older manifest).
    for archive in sorted(zip_dir.glob("*.zip"), reverse=True):
        with zipfile.ZipFile(archive) as package:
            if SPV_MANIFEST in package.namelist():
                return sorted(zip_install.parse_spv_manifest(package.read(SPV_MANIFEST).decode("utf-8")))
    raise SystemExit(f"[linux-release] no {SPV_MANIFEST} in the release zips in {zip_dir}")


def copy_zip(archive: Path, stage: Path, skip) -> int:
    count = 0
    with zipfile.ZipFile(archive) as package:
        for member in package.infolist():
            name = member.filename.replace("\\", "/")
            if member.is_dir() or skip(name):
                continue
            if release_asset_guard._unsafe(name):
                raise SystemExit(f"[linux-release] unsafe archive path {name} in {archive.name}")
            target = stage / name
            target.parent.mkdir(parents=True, exist_ok=True)
            with package.open(member) as source, target.open("wb") as sink:
                while chunk := source.read(1 << 20):
                    sink.write(chunk)
            count += 1
    return count


def is_data(name: str) -> bool:
    """Game data that Windows and Linux share; only the three default engine packs under mods/ ship with the engine."""
    return build_release_macos.is_data(name)


def zip_names(archive: Path) -> list[str]:
    with zipfile.ZipFile(archive) as package:
        return [m.filename.replace("\\", "/") for m in package.infolist() if not m.is_dir()]


def data_zips(zip_dir: Path) -> list[Path]:
    """Every zip that carries shared data, in the Windows install order (known names first, any other layout after)."""
    known = {name: index for index, (name, _, _) in enumerate(zip_install.archive_order(zip_dir))}
    zips = [z for z in zip_dir.glob("*.zip") if any(is_data(n) for n in zip_names(z))]
    return sorted(zips, key=lambda z: (known.get(z.name, len(known)), z.name))


def engine_skip(name: str) -> bool:
    # shaders ship from the Linux install so they stay with their executable
    return (name.lower().endswith(WINDOWS_ONLY_SUFFIXES) or name in WINDOWS_ONLY_NAMES
            or name.startswith("shaders/")
            or name.startswith("modkit/python/")              # the Windows Python of the modkit: no use here (python3 of the system)
            or name.rsplit("/", 1)[-1] == ".gitattributes")   # repo metadata the 0.1.2 base zip carried by mistake


def stage_linux_files(stage: Path, install: Path, editor: Path | None, shaders: list[str]) -> None:
    import shutil
    for name in ("mc2", "crashpad_handler"):
        source = install / name
        if not source.is_file() or not is_elf(source):
            raise SystemExit(f"[linux-release] missing or non-ELF {source}")
        if source.stat().st_size > MAX_ELF_BYTES:   # the box's RelWithDebInfo build is ~350 MB with debug info
            raise SystemExit(f"[linux-release] {source} is {source.stat().st_size} bytes: strip the debug info first "
                             f"(strip --strip-debug; keep the .debug file for crash symbols)")
        if any(lib in source.read_bytes() for lib in (b"libc++.so", b"libc++abi.so", b"libunwind.so")):
            raise SystemExit(f"[linux-release] {source} links LLVM's libc++/libunwind dynamically; a stock Ubuntu "
                             f"24.04 cannot run it (the build must link them statically, see CMakeLists.txt)")
        shutil.copyfile(source, stage / name)
    for library in sorted((install / "lib").glob("*.so.*")):   # FFmpeg; mc2 finds it through its $ORIGIN/lib run path
        if not is_elf(library):
            raise SystemExit(f"[linux-release] non-ELF {library}")
        (stage / "lib").mkdir(exist_ok=True)
        shutil.copyfile(library, stage / "lib" / library.name)
    absent_libs = [name for name in REQUIRED_FFMPEG if not (stage / "lib" / name).is_file()]
    if absent_libs:
        raise SystemExit(f"[linux-release] {install / 'lib'} lacks the required FFmpeg libraries: {', '.join(absent_libs)}")
    spirv =sorted((install / "shaders" / "vulkan").glob("*.spv"))
    have = {item.name for item in spirv}
    absent = [name for name in shaders if name not in have]
    empty = [item.name for item in spirv if item.stat().st_size == 0]
    if not spirv or absent or empty:
        raise SystemExit(f"[linux-release] Linux SPIR-V in {install / 'shaders' / 'vulkan'} is incomplete: "
                         f"{len(absent)} missing ({', '.join(absent[:5])}), {len(empty)} empty ({', '.join(empty[:5])})")
    (stage / "shaders" / "vulkan").mkdir(parents=True, exist_ok=True)
    for item in spirv:
        shutil.copyfile(item, stage / "shaders" / "vulkan" / item.name)
    build_release_macos.stage_shore_foam(stage)
    (stage / "run-mc2").write_bytes(lf_bytes((REPO / "scripts" / "run-mc2-linux.sh").read_bytes()))
    for name in ("CREDITS.txt", "EULA.txt", "LICENSE", "LICENSES.md", "microsoft-files.txt", "THIRD_PARTY_NOTICES.md", "THIRD_PARTY_NOTICES.txt"):
        shutil.copyfile(REPO / name if name == "LICENSE" else REPO / "release" / "notices" / name, stage / name)
    shutil.copytree(REPO / "release" / "licenses", stage / "licenses", dirs_exist_ok=True)
    # libc++, libc++abi and libunwind are linked into the Linux mc2 statically: ship their licence with it
    shutil.copyfile(REPO / "scripts" / "linux" / "LLVM-libcxx.txt", stage / "licenses" / "LLVM-libcxx.txt")
    # the vendored libunwind and Linux Syscall Support (crashpad) notices, byte for byte
    shutil.copyfile(REPO / "3rdparty" / "sentry-native" / "vendor" / "libunwind" / "COPYING", stage / "licenses" / "libunwind-COPYING.txt")
    shutil.copyfile(REPO / "3rdparty" / "sentry-native" / "external" / "crashpad" / "third_party" / "lss" / "lss" / "LICENSE", stage / "licenses" / "lss-LICENSE.txt")
    # the shared notices name only the Windows DLLs and the macOS dylibs: the Linux FFmpeg needs its own source offer
    shutil.copyfile(REPO / "scripts" / "linux" / "FFmpeg-Linux.txt", stage / "licenses" / "FFmpeg-Linux.txt")
    (stage / "icons").mkdir(exist_ok=True)   # the engine sets the window icon from icons/mc2.png (gos_render.cpp)
    shutil.copyfile(REPO / "res" / "icons" / "mc2.png", stage / "icons" / "mc2.png")
    if editor:
        shutil.copyfile(editor, stage / "Mission Editor Shell")
        (stage / "run-editor").write_bytes(lf_bytes(EDITOR_LAUNCHER.encode("utf-8")))


def write_install_notes(stage: Path, zip_dir: Path, bundled: bool) -> None:
    order = [z.name for z in data_zips(zip_dir)]
    # A release zip may also carry Windows binaries; the Linux install keeps only the shared data from it.
    def unzip(name: str) -> str:
        return f"   unzip -o {name} 'data/*' 'paks/*' 'mods/*' 'art/*'"

    updates = [name for name in order if "update" in name]   # installs last, over the base and campaign zips (as on Windows)
    base = [name for name in order if "campaigns" not in name and name not in updates]
    optional = [name for name in order if "campaigns" in name]
    data = "\n".join(map(unzip, base)) if order else "   (no data archives were found next to this build)"
    if optional:   # the community campaigns are optional downloads, as in the Windows release
        data += ("\n\n   Optional: the community campaigns. Download and extract them too if you want them:\n"
                 + "\n".join(map(unzip, optional)))
    if updates:
        data += ("\n\n   Last, over everything above, the update (it replaces files from the zips above):\n"
                 + "\n".join(map(unzip, updates)))
    data += "\n\n   Check each download first:  sha256sum -c SHA256SUMS.txt --ignore-missing"
    template = (REPO / "release" / "INSTALL-LINUX.txt").read_bytes().decode("utf-8")
    where = ("This tarball already contains the game data; skip step 2." if bundled else
             "Extract the shared data archives, in this order, into the same folder (change the zip names to where you\n"
             "   saved them, e.g. ~/Downloads/mc2-base-pt1.zip; the campaign zips are optional):\n" + data +
             "\n\n   unzip prints \"caution: filename not matched\" for a pattern a part does not contain (and exits with 11)."
             "\n   That is normal; the files that do match are still extracted.")
    (stage / "INSTALL-LINUX.txt").write_bytes(lf_bytes(template.replace("@DATA_STEP@", where).replace("@VERSION@", build_release_macos.project_version()).encode("utf-8")))


def tar_stage(stage: Path, out: Path) -> list[tuple[str, int, str]]:
    """Write a reproducible gzip tarball; returns (path, size, sha256) for every file."""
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
            info.mode = 0o755 if item.is_dir() or name in LINUX_EXECUTABLES else 0o644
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


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zip-dir", type=Path, required=True, help="the Windows release zips (the shared paks and campaigns)")
    parser.add_argument("--linux-install", type=Path, required=True, help="Linux install holding mc2, crashpad_handler and shaders/vulkan")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--editor", type=Path, help="the Linux 'Mission Editor Shell' binary (WIP editor)")
    parser.add_argument("--bundle-data", action="store_true", help="also unpack every shared data zip (a self-contained install)")
    args = parser.parse_args()

    zips = sorted(args.zip_dir.glob("*.zip"))
    if not any("mc2.exe" in zip_names(z) for z in zips):
        raise SystemExit(f"[linux-release] no release zip with the engine (mc2.exe) in {args.zip_dir}")
    if args.bundle_data and not data_zips(args.zip_dir):
        raise SystemExit(f"[linux-release] --bundle-data found no data zips in {args.zip_dir}; refusing a bundle without the game data")
    shaders = expected_shaders(args.zip_dir)
    args.out.mkdir(parents=True, exist_ok=True)
    name = BUNDLE_TARBALL if args.bundle_data else ENGINE_TARBALL
    with tempfile.TemporaryDirectory(prefix="mc2-linux-release-") as scratch:
        stage = Path(scratch)
        for archive in zips:   # engine-owned members of every zip, whatever the zip layout
            copy_zip(archive, stage, lambda n: engine_skip(n) or is_data(n))
        stage_linux_files(stage, args.linux_install, args.editor, shaders)
        build_release_macos.stage_installer(stage, [z.name for z in data_zips(args.zip_dir)])
        if args.bundle_data:
            for archive in data_zips(args.zip_dir):
                copy_zip(archive, stage, lambda n: not is_data(n))
        write_install_notes(stage, args.zip_dir, args.bundle_data)
        # Build beside the published files and replace them only after the guard passes: a rejected
        # rerun must not destroy the previous valid release.
        partial = args.out / (".partial-" + name)
        rows = tar_stage(stage, partial)
    tarball = args.out / name
    manifest = args.out / (name + ".manifest.txt")
    partial_manifest = args.out / (".partial-" + name + ".manifest.txt")
    try:
        partial_manifest.write_text("".join(f"{digest}  {size:>12}  {path}\n" for path, size, digest in rows), encoding="utf-8")
        violations = release_asset_guard.scan(partial, extra_executables=())
        if args.bundle_data and STOCK_PAK not in {path for path, _, _ in rows}:
            violations.append(f"{STOCK_PAK}: a data-included bundle must carry the stock pak")
        violations += [f"lib/{name}: the archive lacks this required FFmpeg library" for name in missing_ffmpeg(partial)]
        for violation in violations:
            print(f"[linux-release] guard: {violation}")
        if violations:
            return 1
        os.replace(partial, tarball)
        os.replace(partial_manifest, manifest)
    finally:
        partial.unlink(missing_ok=True)
        partial_manifest.unlink(missing_ok=True)
    print(f"[linux-release] guard PASS {name} ({tarball.stat().st_size} bytes, {len(rows)} files)")
    print(f"[linux-release] manifest {manifest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
