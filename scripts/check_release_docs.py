#!/usr/bin/env python3
"""Fail when the release documents and the upload set disagree.

Every download name in INSTALL.txt, RELEASE_README.md (read from base part 1) and any extra --notes file must be a file in
the output directory, each zip must be named by every one of them, and the counts, sizes and SHA256SUMS.txt lines must
match the real files. Owner 12-05: no wrong tests or incomplete instructions.

A point release ships only mc2-update-<version>.zip (scripts/release_update.py): the guides then ride in that zip, and the previous
release's mc2-base-ptN.zip / mc2-campaigns-ptN.zip may be named (they are downloaded from its release page) without being uploads.

  check_release_docs.py --zip-dir DIR [--notes FILE]... [--refer FILE]... [--no-hash]
    --notes  a document that must name every upload (the release notes)
    --refer  a document that may name uploads (INSTALL-LINUX.txt); every name it uses must exist
"""
from __future__ import annotations

import argparse
import hashlib
import re
import sys
import zipfile
from pathlib import Path

NAME = re.compile(r"mc2-[A-Za-z0-9_.-]*?\.(?:zip|tar\.gz)")
SIZED = re.compile(r"(" + NAME.pattern + r")\s*\(([\d.]+) MB\)")
COUNT = re.compile(r"(?:ALL|all) (\d+) (?:zips|archives)")
GUIDES = ("INSTALL.txt", "RELEASE_README.md")
PREVIOUS = re.compile(r"mc2-(?:base|campaigns)-pt\d+\.zip")
PLATFORM = re.compile(r"mc2-(?:linux|macos)-[A-Za-z0-9_]+\.(?:zip|tar\.gz)")   # the Linux and Mac packages: in SHA256SUMS.txt, not in the Windows guides


def windows_zips(files: dict[str, int]) -> dict[str, int]:
    return {name: size for name, size in files.items() if name.endswith(".zip") and not PLATFORM.fullmatch(name)}


def update_only(files: dict[str, int]) -> bool:
    zips = windows_zips(files)
    return bool(zips) and all(name.startswith("mc2-update-") for name in zips)


def uploads(zip_dir: Path) -> dict[str, int]:
    return {p.name: p.stat().st_size for p in sorted(zip_dir.iterdir())
            if p.is_file() and NAME.fullmatch(p.name)}


def guide_texts(zip_dir: Path) -> dict[str, str]:
    """The guides ride in the last base part, with the other files that still change."""
    parts = sorted(zip_dir.glob("mc2-base-pt*.zip"), key=lambda p: int(p.stem.rsplit("pt", 1)[1]))
    if not parts:
        parts = sorted(zip_dir.glob("mc2-update-*.zip"))   # an update-only release: the guides ride in the update
    if not parts:
        return {}
    with zipfile.ZipFile(parts[-1]) as package:
        return {name: package.read(name).decode("utf-8") for name in GUIDES if name in package.namelist()}


def check_doc(label: str, text: str, files: dict[str, int], *, must_list: bool) -> list[str]:
    problems = []
    zips = windows_zips(files) if label in GUIDES else {name: size for name, size in files.items() if name.endswith(".zip")}
    named = set(NAME.findall(text))
    previous = {n for n in named if update_only(files) and PREVIOUS.fullmatch(n)}   # the previous release's zips: named, not uploaded here
    problems += [f"{label}: names {name}, which is not in the upload set" for name in sorted(named - files.keys() - previous)]
    if must_list:
        problems += [f"{label}: does not name {name}" for name in sorted(zips.keys() - named)]
        for number in COUNT.findall(text):
            if int(number) != len(zips):
                problems.append(f"{label}: says {number} zips, the upload set has {len(zips)}")
    for name, megabytes in SIZED.findall(text):
        if name in files and abs(float(megabytes) - files[name] / 1e6) > 0.06:
            problems.append(f"{label}: {name} is listed as {megabytes} MB, the file is {files[name] / 1e6:.1f} MB")
    if label == "INSTALL.txt" and not text.isascii():
        found = sorted({c for c in text if not c.isascii()})
        problems.append(f"{label}: not plain ASCII (found {found!r}); Notepad on older Windows shows it as garbage")
    if re.search(r"@[A-Z_]+@", text):
        problems.append(f"{label}: unrendered template token")
    return problems


def check_sums(zip_dir: Path, files: dict[str, int], hashes: bool) -> list[str]:
    sums = zip_dir / "SHA256SUMS.txt"
    if not sums.is_file():
        return ["SHA256SUMS.txt is missing"]
    rows = {}
    for line in sums.read_text(encoding="utf-8").splitlines():
        digest, _, name = line.partition(" *")
        rows[name] = digest
    problems = [f"SHA256SUMS.txt: no line for {name}" for name in sorted(files.keys() - rows.keys())]
    problems += [f"SHA256SUMS.txt: line for {name}, which is not in the upload set" for name in sorted(rows.keys() - files.keys())]
    if hashes:
        for name in sorted(rows.keys() & files.keys()):
            digest = hashlib.sha256()
            with open(zip_dir / name, "rb") as source:
                for chunk in iter(lambda: source.read(1 << 20), b""):
                    digest.update(chunk)
            if digest.hexdigest() != rows[name]:
                problems.append(f"SHA256SUMS.txt: hash of {name} differs from the file")
    return problems


def check(zip_dir: Path, notes: list[Path], refer: list[Path], hashes: bool = True) -> list[str]:
    files = uploads(zip_dir)
    if not files:
        return [f"{zip_dir}: no uploads"]
    problems = []
    guides = guide_texts(zip_dir)
    for name in GUIDES:
        if name not in guides:
            problems.append(f"the last base part does not carry {name}")
        else:
            problems += check_doc(name, guides[name], files, must_list=True)
    for path in notes:
        problems += check_doc(path.name, path.read_text(encoding="utf-8"), files, must_list=True)
    for path in refer:
        problems += check_doc(path.name, path.read_text(encoding="utf-8"), files, must_list=False)
    problems += check_sums(zip_dir, files, hashes)
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--zip-dir", type=Path, required=True)
    parser.add_argument("--notes", type=Path, action="append", default=[])
    parser.add_argument("--refer", type=Path, action="append", default=[])
    parser.add_argument("--no-hash", action="store_true")
    args = parser.parse_args()
    problems = check(args.zip_dir, args.notes, args.refer, not args.no_hash)
    for problem in problems:
        print(f"[release-docs] FAIL: {problem}", file=sys.stderr)
    if problems:
        return 1
    print(f"[release-docs] PASS: {len(uploads(args.zip_dir))} uploads match the documents and SHA256SUMS.txt")
    return 0


if __name__ == "__main__":
    sys.exit(main())
