"""Guarded shutil.rmtree for tools that delete a user-supplied output directory.

Refuses a drive/filesystem root, the home dir, the cwd or any ancestor of it, the repo root or any ancestor, a path
with fewer than 3 components, a path holding a .git dir, and (unless force) a non-empty dir that does not carry the
owner marker the tool writes when it creates the dir (or one of the `accept` names).
"""
from __future__ import annotations

import shutil
from pathlib import Path

MARKER = ".mc2-tool-owned"
_REPO_ROOT = Path(__file__).resolve().parents[1]


class RefusedDelete(ValueError):
    pass


def _is_self_or_ancestor(path: Path, other: Path) -> bool:
    return path == other or path in other.parents


def check(path, *, accept=(), force=False) -> Path:
    """Return the resolved path when deleting it is allowed, else raise RefusedDelete."""
    p = Path(path).resolve()
    if p.parent == p or len(p.parts) < 3:
        raise RefusedDelete(f"refusing to delete {p}: root-like path")
    if _is_self_or_ancestor(p, Path.home().resolve()):
        raise RefusedDelete(f"refusing to delete {p}: the home directory or an ancestor of it")
    if _is_self_or_ancestor(p, Path.cwd().resolve()):
        raise RefusedDelete(f"refusing to delete {p}: the current directory or an ancestor of it")
    if _is_self_or_ancestor(p, _REPO_ROOT):
        raise RefusedDelete(f"refusing to delete {p}: the repo root or an ancestor of it")
    if (p / ".git").exists():
        raise RefusedDelete(f"refusing to delete {p}: it holds a .git")
    if p.is_dir() and not force and any(p.iterdir()):
        if not any((p / name).exists() for name in (MARKER, *accept)):
            raise RefusedDelete(f"refusing to delete non-empty {p}: no {MARKER} marker (pass --force to override)")
    return p


def mark(path) -> None:
    """Write the owner marker into a directory the tool just created."""
    (Path(path) / MARKER).write_text("created by an MC2 tool; safe to delete and recreate\n", encoding="utf-8")


def safe_rmtree(path, *, accept=(), force=False, ignore_errors=False) -> None:
    if not Path(path).exists():
        return
    shutil.rmtree(check(path, accept=accept, force=force), ignore_errors=ignore_errors)
