"""Shared, bounded cache for offline shader compiler results and SPIR-V."""

from __future__ import annotations

from collections import Counter
from contextlib import closing
from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import threading
import zlib

import console_child
from smoke_lib import paths

_CACHE_FILE = "spirv-v1.sqlite3"
_MAX_BYTES = 128 * 1024 * 1024
_STATS = Counter()
_STATS_LOCK = threading.Lock()


def hits(kind):
    with _STATS_LOCK:
        return _STATS[kind]


def bytes_id(data):
    return hashlib.sha256(data).hexdigest()


def content_id(path):
    return bytes_id(path.read_bytes())


def digest(*inputs):
    return hashlib.sha256(json.dumps(inputs, separators=(",", ":")).encode()).hexdigest()


@lru_cache(maxsize=32)
def _version(exe, flags, files):
    version = subprocess.run([exe, *flags], capture_output=True, timeout=15,
                             **console_child.child_kwargs(redirected=True))
    return (version.returncode, (version.stdout + version.stderr).decode(errors="replace"), files)


def tool_id(exe, *version_flags, sidecars=()):
    """Include the resolved compiler, version, and identities of its installed binaries."""
    resolved = shutil.which(exe) if exe else None
    if not resolved:
        raise FileNotFoundError(exe)
    path = Path(resolved).resolve()
    files = []
    for candidate in (path, *(path.parent / name for name in sidecars)):
        if candidate.is_file():
            st = candidate.stat()
            files.append((candidate.name, st.st_size, st.st_mtime_ns, st.st_ctime_ns))
    return (str(path), _version(str(path), version_flags, tuple(files)))


def cache_dir():
    if os.environ.get("CONTRACTS_NO_CACHE") == "1":
        return None
    if override := os.environ.get("MC2_SHADER_CACHE_DIR"):
        return Path(override)
    for base in (Path(paths.SCRATCH_ROOT), Path("/workspace/cache")):
        if base.is_absolute() and base.is_dir():
            return base / "shader-cache"
    return None


def _connect(directory):
    directory.mkdir(parents=True, exist_ok=True)
    return sqlite3.connect(directory / _CACHE_FILE, timeout=1)


def _read(directory, key):
    if not (directory / _CACHE_FILE).is_file():
        return None
    try:
        with closing(_connect(directory)) as db:
            row = db.execute("SELECT ok, diagnostic, spv, checksum FROM results WHERE key = ?", (key,)).fetchone()
        if row:
            ok, diagnostic, packed, checksum = row
            spv = zlib.decompress(packed) if ok else b""
            if hashlib.sha256(spv).digest() == checksum:
                return bool(ok), diagnostic, spv
    except (OSError, sqlite3.Error, zlib.error):
        pass
    return None


def _store(directory, key, ok, diagnostic, spv):
    packed = zlib.compress(spv, level=1) if ok else b""
    if len(packed) + len(diagnostic.encode()) > _MAX_BYTES // 8:
        return
    try:
        with closing(_connect(directory)) as db, db:
            page_size = db.execute("PRAGMA page_size").fetchone()[0]
            limit = _MAX_BYTES // page_size
            db.execute(f"PRAGMA max_page_count = {limit}")
            db.execute("CREATE TABLE IF NOT EXISTS results (key TEXT UNIQUE, ok INTEGER, diagnostic TEXT, "
                       "spv BLOB, checksum BLOB)")
            db.execute("BEGIN IMMEDIATE")
            count = db.execute("PRAGMA page_count").fetchone()[0]
            free = db.execute("PRAGMA freelist_count").fetchone()[0]
            if count - free > limit * 3 // 4:
                db.execute("DELETE FROM results WHERE rowid IN "
                           "(SELECT rowid FROM results ORDER BY rowid LIMIT (SELECT count(*) / 4 + 1 FROM results))")
            db.execute("INSERT OR IGNORE INTO results VALUES (?, ?, ?, ?, ?)",
                       (key, ok, diagnostic, packed, hashlib.sha256(spv).digest()))
    except (OSError, sqlite3.Error):
        # A full/busy/unavailable cache must never change the compile verdict.
        pass


def get_or_run(kind, key, out, run):
    """run() returns (ok, diagnostics, reusable). Exceptions are never stored."""
    directory = cache_dir() if key else None
    if directory is not None:
        if (result := _read(directory, key)) is not None:
            ok, diagnostic, spv = result
            if ok:
                out.write_bytes(spv)
            with _STATS_LOCK:
                _STATS[kind] += 1
            return ok, diagnostic
    ok, diagnostic, reusable = run()
    if directory is not None and reusable:
        _store(directory, key, ok, diagnostic, out.read_bytes() if ok else b"")
    return ok, diagnostic


def compile_spirv(kind, key, cmd, out, *, portable_paths=()):
    """Run a compiler with a caller-supplied content key and require a real output."""
    def run():
        result = subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=60,
                                **console_child.child_kwargs(redirected=True))
        diagnostic = (result.stdout + result.stderr).strip()
        # Tool diagnostics often print the absolute source/output path. Bind them to this invocation.
        for index, path in enumerate(portable_paths):
            diagnostic = diagnostic.replace(str(path.resolve()), f"<shader-path:{index}>")
            if path.is_absolute():
                diagnostic = diagnostic.replace(str(path), f"<shader-path:{index}>")
        ok = result.returncode == 0 and out.is_file()
        # Ordinary shader errors are reusable. Launch failures, crashes and missing outputs aren't.
        reusable = ok or (result.returncode in (1, 2, -1, 255, 0xFFFFFFFF) and bool(diagnostic))
        return ok, diagnostic, reusable

    out.unlink(missing_ok=True)
    ok, diagnostic = get_or_run(kind, key, out, run)
    for index, path in enumerate(portable_paths):
        diagnostic = diagnostic.replace(f"<shader-path:{index}>", str(path))
    return ok, diagnostic
