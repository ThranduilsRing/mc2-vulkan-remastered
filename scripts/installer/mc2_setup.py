"""MC2 release installer. Run with python -m scripts.installer.mc2_setup.

ReleaseManifest is the wire format of make_release_manifest.build.
A release URL identifies an immutable platform release directory containing
manifest.json, its detached Ed25519 signature and the named assets.
"""

import argparse
from contextlib import contextmanager
from hashlib import sha256
from http.client import HTTPException
import json
import ntpath
import os
from pathlib import Path, PureWindowsPath
import re
import shutil
import stat
from typing import Literal, NotRequired, TypedDict
from urllib.request import Request, urlopen
from uuid import uuid4

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

from tools.validate_mod_package import safe_path

RELEASE_PUBLIC_KEY: bytes | None = None  # Pin the release team's public key at packaging.
PREFS_SEED = "prefs.cfg"
CHUNK = 1024 * 1024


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
    notes: NotRequired[list[str]]


def protected(path: str, selected_mods: tuple[str, ...] = ()) -> bool:
    """Player files and installer state are outside payload ownership on both platforms."""
    if not safe_path(path) or any(ord(char) < 32 for char in path):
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
                         "imgui.ini", "orgprefs.cfg", "mods.cfg", "mods_active.cfg", "savegame", "saves", "cache", "crashes", "debug_state",
                         "pipeline-warm", "logs"}
            or parts[:2] == ["data", "savegame"]
            or (parts[0].startswith("prefs") and parts[0].endswith(".cfg") and path != PREFS_SEED))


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
        parents = {}
        if not manifest["files"]:
            raise ValueError("empty release")
        for file in manifest["files"]:
            path = file["path"]
            if protected(path, mods) or path.casefold() in seen:
                raise ValueError(f"protected or duplicate path: {path}")
            seen.add(path.casefold())
            for parent in PureWindowsPath(path).parents:
                name = parent.as_posix()
                if parents.setdefault(name.casefold(), name) != name:
                    raise ValueError(f"inconsistent directory case: {name}")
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
        if seen.intersection(parents):
            raise ValueError("release path is both a file and a directory")
    except (KeyError, TypeError) as exc:
        raise ValueError(f"malformed release manifest: {exc}") from exc


def read_signed_manifest(raw: bytes, signature: bytes) -> ReleaseManifest:
    """Authenticate exact manifest bytes with the pinned Ed25519 key before trusting paths."""
    try:
        Ed25519PublicKey.from_public_bytes(_key()).verify(signature, raw)
    except InvalidSignature as exc:
        raise ValueError("invalid release manifest signature") from exc
    manifest = json.loads(raw)
    validate_manifest(manifest)
    return manifest


def _file(path, *, directory=False):
    """Inspect without following symlinks, Windows junctions or other reparse points."""
    try:
        info = path.lstat()
    except FileNotFoundError:
        return None
    kind = stat.S_ISDIR if directory else stat.S_ISREG
    if (not kind(info.st_mode)
            or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
            or (not directory and info.st_nlink != 1)):
        raise ValueError(f"unsafe install path: {path}")
    return info


def _path(root, name):
    path = root
    parts = name.split("/")
    for component in parts[:-1]:
        path = path / component
        _file(path, directory=True)
    path = path / parts[-1]
    _file(path)
    return path


def _matches(path, row):
    info = _file(path)
    if info is None or info.st_size != row["bytes"]:
        return False
    with path.open("rb") as stream:
        return _sha256_stream(stream) == row["sha256"]


def _sha256_stream(stream):
    digest = sha256()
    for chunk in iter(lambda: stream.read(CHUNK), b""):
        digest.update(chunk)
    return digest.hexdigest()


def _read_json(path, default=None):
    return json.loads(path.read_bytes()) if _file(path) else default


def _write_json(path, data):
    temp = path.with_name(uuid4().hex + ".tmp")
    try:
        with temp.open("xb") as stream:
            stream.write(json.dumps(data).encode())
            stream.flush()
            os.fsync(stream.fileno())
        temp.replace(path)
    finally:
        temp.unlink(missing_ok=True)


def _asset(release_url, name):
    return release_url.rstrip("/") + "/" + name


def _prefix(partial, checkpoint, total):
    info = _file(partial)
    saved = _read_json(checkpoint)
    if info and saved and 0 < info.st_size < total and info.st_size == saved["bytes"]:
        if _matches(partial, saved):
            return info.st_size, saved["etag"]
    return 0, None


def download_part(release_url: str, part: ReleasePart, cache: Path) -> Path:
    """Return a verified asset. cache/<sha256>.partial retains bytes for HTTP Range resume."""
    total = part["bytes"]
    if not 0 < total <= 19 * 1024**3 // 10 or not re.fullmatch(r"[0-9a-f]{64}", part["sha256"]):
        raise ValueError("invalid part size or hash")
    cache.mkdir(parents=True, exist_ok=True)
    _file(cache, directory=True)
    target = cache / part["sha256"]
    if _matches(target, part):
        return target
    partial = target.with_suffix(".partial")
    checkpoint = target.with_suffix(".json")
    if not _matches(partial, part):
        start, etag = _prefix(partial, checkpoint, total)
        headers = {"Range": f"bytes={start}-"} if start else {}
        if etag:
            headers["If-Range"] = etag
        with urlopen(Request(_asset(release_url, part["name"]), headers=headers), timeout=30) as response:
            received_tag = response.headers.get("ETag")
            if response.status == 206 and start:
                if (response.headers.get("Content-Range") != f"bytes {start}-{total - 1}/{total}"
                        or (etag and received_tag and etag != received_tag)):
                    raise ValueError("part response does not match requested range or identity")
            elif response.status == 200:
                start = 0
            else:
                raise ValueError(f"unexpected part status: {response.status}")
            length = response.headers.get("Content-Length")
            if length is not None and length != str(total - start):
                raise ValueError("part response length mismatch")
            checkpoint.unlink(missing_ok=True)
            try:
                with partial.open("ab" if start else "wb") as stream:
                    remaining = total - start
                    while chunk := response.read1(CHUNK):
                        remaining -= len(chunk)
                        if remaining < 0:
                            raise ValueError("part response exceeds declared size")
                        stream.write(chunk)
                    if remaining:
                        raise OSError(f"interrupted part: {part['name']}")
            finally:
                if partial.exists() and 0 < partial.stat().st_size < total:
                    with partial.open("rb") as stream:
                        _write_json(checkpoint, {
                            "bytes": partial.stat().st_size, "sha256": _sha256_stream(stream),
                            "etag": received_tag if received_tag and received_tag.startswith('"') else None,
                        })
        print(f"{part['name']}: transferred {total - start} bytes from offset {start}")
    if not _matches(partial, part):
        partial.unlink()
        raise ValueError(f"part sha256 mismatch: {part['name']}")
    partial.replace(target)
    checkpoint.unlink(missing_ok=True)
    return target


def _key():
    if RELEASE_PUBLIC_KEY is None:
        raise ValueError("installer has no pinned release public key")
    return RELEASE_PUBLIC_KEY


@contextmanager
def _locked(install, *, create=False):
    install = install.absolute()
    for parent in reversed(install.parents):
        _file(parent, directory=True)
    _file(install, directory=True)
    meta = install / ".mc2-setup"
    _file(meta, directory=True)
    if create:
        meta.mkdir(parents=True, exist_ok=True)
    lock = meta / "lock"
    _file(lock)
    with lock.open("a+b") as stream:
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
        _recover(install, meta)
        yield meta


def _generation(meta, name):
    if not re.fullmatch(r"[0-9a-f]{32}", name):
        raise ValueError("invalid generation ID")
    path = meta / name
    _file(path, directory=True)
    return path


def _inventory(meta, active):
    generation = _generation(meta, active["generation"])
    raw = _path(generation, "manifest.json").read_bytes()
    signature = _path(generation, "manifest.json.sig").read_bytes()
    manifest = read_signed_manifest(raw, signature)
    return manifest, _owned(manifest, active["mods"])


def _owned(manifest, mods):
    if not set(mods) <= set(manifest["mods"]):
        raise ValueError("selected mod is absent from this release")
    return {row["path"]: row for row in manifest["files"]
            if row["path"] != PREFS_SEED and not protected(row["path"], mods)}


def _recover(install, meta):
    pending = meta / "pending.json"
    txn = _read_json(pending)
    if txn is None:
        return
    generation = _generation(meta, txn["id"])
    state = _read_json(meta / "state.json", {})
    if state.get("last") != txn["id"]:
        for name, existed, staged in reversed(txn["changes"]):
            # Revalidate journal paths as well as live filesystem objects.
            if protected(name, txn["mods"]):
                raise ValueError(f"unsafe recovery path: {name}")
            live = _path(install, name)
            saved = _path(generation, "old/" + name)
            if saved.exists():
                saved.replace(live)
            elif not existed and staged and not _path(generation, "new/" + name).exists():
                live.unlink(missing_ok=True)
    pending.unlink()


def _damaged(install, owned):
    damaged = []
    for name, row in owned.items():
        try:
            healthy = _matches(_path(install, name), row)
        except ValueError:
            healthy = False
        if not healthy:
            damaged.append(name)
    return damaged


def _switch(install, meta, generation, old, staged, state, mods):
    """Publish files with a recoverable rename journal, committing state last."""
    changes = []
    for name in dict.fromkeys([*old, *staged]):
        live = _path(install, name)
        exists = live.exists()
        if exists and name not in old:
            raise ValueError(f"unowned install path: {name}")
        if exists:
            (generation / "old" / name).parent.mkdir(parents=True, exist_ok=True)
        if name in staged:
            live.parent.mkdir(parents=True, exist_ok=True)
        changes.append((name, exists, name in staged))
    _write_json(meta / "pending.json", {"id": generation.name, "changes": changes, "mods": sorted(mods)})
    try:
        for name, exists, publish in changes:
            live = _path(install, name)
            if exists:
                live.replace(generation / "old" / name)
            if publish:
                (generation / "new" / name).replace(live)
        _write_json(meta / "state.json", state)
    finally:
        _recover(install, meta)


def _state_generations(state):
    previous = state.get("previous")
    kept = {state["active"]["generation"]} if state else set()
    if previous:
        kept.update((previous["active"]["generation"], previous["backup"]))
    return kept


@contextmanager
def _staging(meta, state):
    generation = _generation(meta, uuid4().hex)
    generation.mkdir()
    try:
        yield generation
    finally:
        if not (meta / "pending.json").exists():
            kept = _state_generations(_read_json(meta / "state.json", {}))
            for obsolete in (_state_generations(state) | {generation.name}) - kept:
                shutil.rmtree(_generation(meta, obsolete), ignore_errors=True)


def verify(install: Path) -> list[str]:
    """Return missing or damaged owned paths in the active authenticated inventory."""
    with _locked(install) as meta:
        state = _read_json(meta / "state.json")
        if state is None:
            raise ValueError("no active release")
        _, owned = _inventory(meta, state["active"])
        return _damaged(install, owned)


def _stage_file(target, row, assets):
    target.parent.mkdir(parents=True, exist_ok=True)
    with target.open("xb") as output:
        for span in row["parts"]:
            with assets[span["name"]].open("rb") as source:
                source.seek(span["part_offset"])
                remaining = span["bytes"]
                while remaining:
                    chunk = source.read(min(CHUNK, remaining))
                    if not chunk:
                        raise ValueError(f"truncated span: {row['path']}")
                    output.write(chunk)
                    remaining -= len(chunk)
    if row["path"] in {"mc2", "mc2_asset_viewer", "EditRel"} and os.name != "nt":
        target.chmod(0o755)


def _fetch_manifest(release_url):
    _key()
    with urlopen(_asset(release_url, "manifest.json"), timeout=30) as response:
        raw = response.read()
    with urlopen(_asset(release_url, "manifest.json.sig"), timeout=30) as response:
        signature = response.read(65)
    return raw, signature, read_signed_manifest(raw, signature)


def apply_release(action: Literal["install", "update", "repair"], install: Path, release_url: str,
                  *, selected_mods: tuple[str, ...] | None = ()) -> None:
    """Stage the signed release and preserve the last playable generation on failure.

    Repair restores only damaged owned files. Existing player files and unowned
    files in a selected mod directory survive every operation.
    """
    if action not in ("install", "update", "repair"):
        raise ValueError(f"unknown release action: {action}")
    raw, signature, manifest = _fetch_manifest(release_url)
    if selected_mods is None:
        selected_mods = tuple(manifest["mods"]) if action == "install" else ()
    with _locked(install, create=action == "install") as meta:
        state = _read_json(meta / "state.json", {})
        if bool(state) == (action == "install"):
            raise ValueError("install requires a fresh target; update and repair require an active release")
        active = state.get("active")
        previous = state.get("previous")
        old = {}
        if active:
            installed, old = _inventory(meta, active)
            installed_raw = _path(_generation(meta, active["generation"]), "manifest.json").read_bytes()
            if manifest["version"] == installed["version"] and raw != installed_raw:
                raise ValueError("release version already identifies a different inventory")
            if action == "repair" and (raw != installed_raw or selected_mods):
                raise ValueError("repair requires the active signed inventory and mod selection")
            if not selected_mods:
                selected_mods = tuple(mod for mod in active["mods"] if mod in manifest["mods"])
        owned = _owned(manifest, selected_mods)
        if not owned:
            raise ValueError("selected inventory is empty")
        damaged = _damaged(install, old)
        if action == "update":
            if damaged:
                raise ValueError(f"repair the active release before updating: {damaged[0]}")
            if raw == installed_raw and set(selected_mods) == set(active["mods"]):
                print(f"{manifest['version']} already installed")
                return
        needed = owned
        if action == "install" and not _path(install, PREFS_SEED).exists():
            needed = owned | {row["path"]: row for row in manifest["files"] if row["path"] == PREFS_SEED}
        if action == "repair":
            needed = {name: owned[name] for name in damaged}
            old = needed
        for name in needed:
            if _path(install, name).exists() and name not in old:
                raise ValueError(f"unowned install path: {name}")
        spans = {span["name"] for name, row in needed.items()
                 if action == "repair" or name not in old or old[name]["sha256"] != row["sha256"]
                 for span in row["parts"]}
        parts = [part for part in manifest["parts"] if part["name"] in spans]
        cache = meta / "parts"
        _file(cache, directory=True)
        unique = {part["sha256"]: part for part in parts}
        transfer = sum(part["bytes"] for part in unique.values() if not _matches(cache / part["sha256"], part))
        staged_bytes = sum(row["bytes"] for row in needed.values())
        print(f"{action} {manifest['version']} from {release_url} | transfer up to {transfer} bytes | "
              f"install {sum(row['bytes'] for row in owned.values())} bytes | "
              f"staging up to {staged_bytes + transfer} bytes")
        if not needed:
            return
        with _staging(meta, state) as generation:
            assets = {part["name"]: download_part(release_url, part, cache) for part in parts}
            for name, row in needed.items():
                target = generation / "new" / name
                if action != "repair" and name in old and old[name]["sha256"] == row["sha256"]:
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(_path(install, name), target)
                else:
                    _stage_file(target, row, assets)
                if not _matches(target, row):
                    raise ValueError(f"reconstructed file sha256 mismatch: {name}")
            if action != "repair":
                (generation / "manifest.json").write_bytes(raw)
                (generation / "manifest.json.sig").write_bytes(signature)
                if active:
                    previous = {"active": active, "backup": generation.name}
                active = {"generation": generation.name, "mods": selected_mods}
            _switch(install, meta, generation, old, needed,
                    {"last": generation.name, "active": active, "previous": previous},
                    set(selected_mods) | set(state.get("active", {}).get("mods", ())))


def rollback(install: Path) -> None:
    """Reactivate the previous verified generation and preserve player state."""
    with _locked(install) as meta:
        state = _read_json(meta / "state.json", {})
        previous = state.get("previous")
        if not previous:
            raise ValueError("no previous release")
        active = previous["active"]
        _, old = _inventory(meta, state["active"])
        _, owned = _inventory(meta, active)
        backup = _generation(meta, previous["backup"])
        with _staging(meta, state) as generation:
            for name, row in owned.items():
                source = _path(backup, "old/" + name)
                target = generation / "new" / name
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, target)
                if not _matches(target, row):
                    raise ValueError(f"damaged previous release: {name}")
            _switch(install, meta, generation, old, owned,
                    {"last": generation.name, "active": active, "previous": None},
                    set(active["mods"]) | set(state["active"]["mods"]))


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
            apply_release(args.action, args.directory, args.release_url,
                          selected_mods=tuple(args.mod) if args.mod else None)
    except (ValueError, OSError, HTTPException) as exc:
        parser.exit(1, f"{exc}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
