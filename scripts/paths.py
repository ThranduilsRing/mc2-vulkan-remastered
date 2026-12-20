"""Project roots: the environment first, today's PC values as the defaults.

Tools and tests used to spell these out per machine (F:/mc2-tmp, E:/mc2-archive-2026-10, the owner's install), so a path
was right on one PC and wrong everywhere else. Read a root here instead of writing a drive letter:
`py -3 tools/new_drive_paths.py --check` refuses a new one.

  TMP           MC2_TMP           F:/mc2-tmp          lane scratch: build trees, downloads, per-slot notes
  PROOFS        MC2_PROOFS        E:/mc2-live/proofs       proof receipts, one directory per lane
  ARCHIVE       MC2_ARCHIVE       E:/mc2-archive-2026-10   crash dumps, symbols, retired proofs; never deleted
  INSTALLS      MC2_INSTALLS      F:/mc2-installs     lane and precheck installs, one directory per install
  OWNER_INSTALL MC2_OWNER_INSTALL A:/Games/mc2-opengl/mc2-win64-v0.4   the owner's install: the reference and mod root;
                                                                         never written by a lane
"""
from __future__ import annotations

import os
import sys
from pathlib import Path


def root(env: str, default: str) -> Path:
    """A root from the environment variable `env` (an absolute path), else its PC default."""
    return Path(os.environ.get(env) or default)


TMP = root("MC2_TMP", "F:/mc2-tmp")  # drive-path: ok the one home of the PC defaults; every root reads its env var first
PROOFS = root("MC2_PROOFS", "E:/mc2-live/proofs")  # drive-path: ok the one home of the PC defaults
ARCHIVE = root("MC2_ARCHIVE", "E:/mc2-archive-2026-10")  # drive-path: ok the one home of the PC defaults
INSTALLS = root("MC2_INSTALLS", "F:/mc2-installs")  # drive-path: ok the one home of the PC defaults
DEPS = root("MC2_DEPS", "A:/mc2-deps" if os.name == "nt" else str(Path.home() / ".cache/mc2-deps"))  # drive-path: ok stable shared dependency default
OWNER_INSTALL = root("MC2_OWNER_INSTALL", "A:/Games/mc2-opengl/mc2-win64-v0.4")  # drive-path: ok the one home of the PC defaults


def executable(name: str, platform: str | None = None) -> str:
    """Name a native executable, preserving an existing Windows suffix."""
    platform = sys.platform if platform is None else platform
    stem = name[:-4] if name.lower().endswith(".exe") else name
    return stem + ".exe" if platform == "win32" else stem
