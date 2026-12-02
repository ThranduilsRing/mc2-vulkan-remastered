"""Offline installer contract. Run with python -m scripts.installer.mc2_setup.

ReleaseManifest is the wire format of make_release_manifest.build at 298f86289.
A release URL identifies an immutable platform release directory containing
manifest.json, its detached Ed25519 signature and the named assets.
"""

import argparse
import ntpath
from pathlib import Path, PureWindowsPath
import re
from typing import Literal, NotRequired, TypedDict

from tools.validate_mod_package import safe_path


class ReleasePart(TypedDict):
    name: str
    bytes: int
    sha256: str


class FileSpan(TypedDict):
    """File offset and source part offset are byte offsets from their respective starts."""

    name: str
    offset: int
    part_offset: int
    bytes: int


class ReleaseFile(TypedDict):
    path: str
    bytes: int
    sha256: str
    parts: list[FileSpan]


class ReleaseManifest(TypedDict):
    version: str
    build_sha: str
    mods: list[str]
    parts: list[ReleasePart]
    files: list[ReleaseFile]
    loose_classes: NotRequired[dict[str, dict[str, int]]]


def protected(path: str, selected_mods: tuple[str, ...] = ()) -> bool:
    """Player files and installer state are outside payload ownership on both platforms."""
    if not safe_path(path):
        return True
    if hasattr(ntpath, "isreserved"):
        reserved = ntpath.isreserved(path)
    else:  # Python 3.11 and 3.12
        reserved = any(PureWindowsPath(p).is_reserved() for p in path.split("/"))
    if reserved:
        return True
    parts = path.casefold().split("/")
    if parts[0] == "mods":
        return len(parts) < 3 or parts[1] not in selected_mods
    return (parts[0] in {"options.cfg", "launcher_env.json", "saved_bookmarks", "editor_recent.txt",
                         "imgui.ini", "mods.cfg", "mods_active.cfg", "savegame", "saves", "cache", "crashes", "debug_state",
                         "pipeline-warm", "logs"}
            or parts[:2] == ["data", "savegame"]
            or (parts[0].startswith("prefs") and parts[0].endswith(".cfg")))


def validate_manifest(manifest: ReleaseManifest) -> None:
    """Check a parsed manifest's ownership and byte layout before planning any downloads."""
    def size(row, key="bytes", minimum=0):
        n = row[key]
        if type(n) is not int or n < minimum:
            raise ValueError(f"invalid {key}")
        return n

    def digest(row):
        if not re.fullmatch(r"[0-9a-f]{64}", row["sha256"]):
            raise ValueError("invalid sha256")

    try:
        if not isinstance(manifest["version"], str) or not manifest["version"].strip():
            raise ValueError("missing version")
        if not re.fullmatch(r"[0-9a-f]{40}", manifest["build_sha"]):
            raise ValueError("invalid build SHA")
        for field in ("mods", "files", "parts"):
            if not isinstance(manifest[field], list):
                raise ValueError(f"expected list for {field}")
        mods = tuple(manifest["mods"])
        if any(not re.fullmatch(r"[a-z0-9][a-z0-9._-]*", mod) for mod in mods):
            raise ValueError("invalid mod id")
        parts = {}
        for part in manifest["parts"]:
            name = part["name"]
            if not re.fullmatch(r"payload-[0-9]{4,}\.part", name) or name in parts:
                raise ValueError("invalid or duplicate part name")
            digest(part)
            parts[name] = size(part, minimum=1)
            if parts[name] > 19 * 1024**3 // 10:
                raise ValueError("part exceeds 1.9 GiB")
        seen = set()
        if not manifest["files"]:
            raise ValueError("empty release")
        for file in manifest["files"]:
            path = file["path"]
            if protected(path, mods) or path.casefold() in seen:
                raise ValueError(f"protected or duplicate path: {path}")
            seen.add(path.casefold())
            digest(file)
            offset = 0
            if not isinstance(file["parts"], list):
                raise ValueError("expected file spans")
            for span in file["parts"]:
                count = size(span, minimum=1)
                if size(span, "offset") != offset or size(span, "part_offset") + count > parts[span["name"]]:
                    raise ValueError("discontinuous or out-of-bounds file span")
                offset += count
            if offset != size(file):
                raise ValueError("file size differs from spans")
    except (KeyError, TypeError) as exc:
        raise ValueError(f"malformed release manifest: {exc}") from exc


def read_signed_manifest(raw: bytes, signature: bytes, public_key: bytes) -> ReleaseManifest:
    """Authenticate exact manifest bytes with the pinned Ed25519 key before trusting paths."""
    raise NotImplementedError("github-installer: verify signed release")


def download_part(release_url: str, part: ReleasePart, cache: Path) -> Path:
    """Return a verified asset. cache/<sha256>.partial retains bytes for HTTP Range resume."""
    raise NotImplementedError("github-installer: resume and verify immutable part")


def verify(install: Path) -> list[str]:
    """Return missing or damaged owned paths in the active authenticated inventory."""
    raise NotImplementedError("github-installer: verify active install")


def apply_release(action: Literal["install", "update", "repair"], install: Path, release_url: str,
                  *, selected_mods: tuple[str, ...] = ()) -> None:
    """Stage the signed release and preserve the last playable generation on failure.

    Repair restores only damaged owned files. Existing player files and unowned
    files in a selected mod directory survive every operation.
    """
    raise NotImplementedError("github-installer: transactional install/update/repair")


def rollback(install: Path) -> None:
    """Reactivate the previous verified generation and preserve player state."""
    raise NotImplementedError("github-installer: rollback")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    for name in ("install", "update", "repair", "verify", "rollback"):
        command = commands.add_parser(name)
        command.add_argument("directory", type=Path)
        if name in ("install", "update", "repair"):
            command.add_argument("release_url", help="immutable release asset directory")
            command.add_argument("--mod", action="append", default=[], help="selected release mod ID")
    args = parser.parse_args(argv)
    try:
        if args.action == "verify":
            damaged = verify(args.directory)
            for path in damaged:
                print(path)
            return int(bool(damaged))
        if args.action == "rollback":
            rollback(args.directory)
        else:
            apply_release(args.action, args.directory, args.release_url, selected_mods=tuple(args.mod))
    except (ValueError, OSError, NotImplementedError) as exc:
        parser.exit(1, f"{exc}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
