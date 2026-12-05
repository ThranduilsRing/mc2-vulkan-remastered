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
import release_asset_guard  # noqa: E402
import test_release_zip_install as zip_install  # noqa: E402

ENGINE_ZIP = "mc2-remastered-engine.zip"
ENGINE_TARBALL = "mc2-linux-x86_64.tar.gz"
BUNDLE_TARBALL = "mc2-linux-x86_64-bundle.tar.gz"
# Windows-only engine zip members: binaries, runtime DLLs, launchers and the Windows player guides.
WINDOWS_ONLY_SUFFIXES = (".exe", ".dll", ".bat", ".pdb")
WINDOWS_ONLY_NAMES = {"INSTALL.txt", "RELEASE_README.md"}
LINUX_EXECUTABLES = ("mc2", "crashpad_handler", "Mission Editor Shell", "run-mc2", "run-editor")
EDITOR_LAUNCHER = '#!/bin/sh\nset -eu\ncd -- "$(dirname -- "$0")"\nexec "./Mission Editor Shell" "$@"\n'
MIN_ELF = b"\x7fELF"


def is_elf(path: Path) -> bool:
    with path.open("rb") as stream:
        return stream.read(4) == MIN_ELF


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


def engine_skip(name: str) -> bool:
    # shaders ship from the Linux install so they stay with their executable
    return (name.lower().endswith(WINDOWS_ONLY_SUFFIXES) or name in WINDOWS_ONLY_NAMES
            or name.startswith("shaders/"))


def stage_linux_files(stage: Path, install: Path, editor: Path | None) -> None:
    import shutil
    for name in ("mc2", "crashpad_handler"):
        source = install / name
        if not source.is_file() or not is_elf(source):
            raise SystemExit(f"[linux-release] missing or non-ELF {source}")
        shutil.copyfile(source, stage / name)
    spirv = sorted((install / "shaders" / "vulkan").glob("*.spv"))
    if not spirv or any(item.stat().st_size == 0 for item in spirv):
        raise SystemExit(f"[linux-release] missing baked Vulkan SPIR-V in {install / 'shaders' / 'vulkan'}")
    (stage / "shaders" / "vulkan").mkdir(parents=True, exist_ok=True)
    for item in spirv:
        shutil.copyfile(item, stage / "shaders" / "vulkan" / item.name)
    shutil.copyfile(REPO / "scripts" / "run-mc2-linux.sh", stage / "run-mc2")
    for name in ("CREDITS.txt", "EULA.txt", "license.txt", "LICENSES.md", "THIRD_PARTY_NOTICES.md", "THIRD_PARTY_NOTICES.txt"):
        shutil.copyfile(REPO / name, stage / name)
    shutil.copytree(REPO / "licenses", stage / "licenses", dirs_exist_ok=True)
    if editor:
        shutil.copyfile(editor, stage / "Mission Editor Shell")
        (stage / "run-editor").write_text(EDITOR_LAUNCHER, encoding="utf-8")


def write_install_notes(stage: Path, zip_dir: Path, bundled: bool) -> None:
    order = [name for name, _, _ in zip_install.archive_order(zip_dir) if name != ENGINE_ZIP and (zip_dir / name).is_file()]
    data = "\n".join(f"   unzip -o {name}" for name in order) if order else "   (no data archives were found next to this build)"
    template = (REPO / "INSTALL-LINUX.txt").read_text(encoding="utf-8")
    where = ("This tarball already contains the game data; skip step 2." if bundled else
             "Extract the shared data archives, in this order, into the same folder:\n" + data)
    (stage / "INSTALL-LINUX.txt").write_text(template.replace("@DATA_STEP@", where), encoding="utf-8")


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

    engine = args.zip_dir / ENGINE_ZIP
    if not engine.is_file():
        raise SystemExit(f"[linux-release] missing {engine}")
    args.out.mkdir(parents=True, exist_ok=True)
    name = BUNDLE_TARBALL if args.bundle_data else ENGINE_TARBALL
    with tempfile.TemporaryDirectory(prefix="mc2-linux-release-") as scratch:
        stage = Path(scratch)
        copy_zip(engine, stage, engine_skip)
        stage_linux_files(stage, args.linux_install, args.editor)
        if args.bundle_data:
            for archive, _, _ in zip_install.archive_order(args.zip_dir):
                if archive != ENGINE_ZIP and (args.zip_dir / archive).is_file():
                    copy_zip(args.zip_dir / archive, stage, lambda _name: False)
        write_install_notes(stage, args.zip_dir, args.bundle_data)
        rows = tar_stage(stage, args.out / name)
    tarball = args.out / name
    manifest = args.out / (name + ".manifest.txt")
    manifest.write_text("".join(f"{digest}  {size:>12}  {path}\n" for path, size, digest in rows), encoding="utf-8")
    violations = release_asset_guard.scan(tarball, extra_executables=())
    for violation in violations:
        print(f"[linux-release] guard: {violation}")
    if violations:
        return 1
    print(f"[linux-release] guard PASS {name} ({tarball.stat().st_size} bytes, {len(rows)} files)")
    print(f"[linux-release] manifest {manifest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
