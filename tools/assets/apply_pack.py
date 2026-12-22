#!/usr/bin/env python3
"""Swap an install to packed content from a pack_assets.py build.

  apply_pack.py <install> <packs-dir> [--dry-run] [--clone-from SRC]

Adds each pack (paks/loose.mc2pak, mods/<id>/mod.mc2pak) and removes the loose / legacy files it supersedes. Every removal is
sha256-checked against the manifest (a file that changed since the pack was built is kept and reported); every added pack is
sha256-verified after the copy. --dry-run lists every add and remove and changes nothing. --clone-from first makes <install> a
hardlink clone of SRC (same drive; no extra space), so the source install stays untouched.
"""
import argparse, hashlib, json, os, shutil, stat, sys, tempfile
from pathlib import Path

def sha256(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for c in iter(lambda: f.read(1 << 20), b''):
            h.update(c)
    return h.hexdigest()


def stage_copy(src, dst, digest=None):
    """Copy src to a private file beside dst, check it and return its path; dst is not touched. A failed copy leaves nothing behind."""
    dst = Path(dst)
    with tempfile.NamedTemporaryFile(dir=dst.parent, delete=False) as stream:
        pending = Path(stream.name)
    try:
        shutil.copyfile(src, pending)
        if digest is not None and sha256(pending) != digest:
            raise ValueError(f'{dst}: sha256 mismatch before replacement')
    except BaseException:
        pending.unlink(missing_ok=True)
        raise
    return pending

def atomic_copy(src, dst, digest=None):
    """Publish a private inode; an install may share the old inode with its seed."""
    pending = stage_copy(src, dst, digest)
    try:
        os.replace(pending, dst)
    finally:
        pending.unlink(missing_ok=True)

def clone(src, dst, superseded=None):
    """Copy (or hardlink, same drive) src to dst, leaving out every file the packs supersede whose sha256 still matches the manifest.
    A folder that cannot be listed, an entry that cannot be looked at and a linked folder raise: os.walk leaves them out without a word,
    and the clone would then lack files."""
    superseded = superseded or {}
    folders = [Path()]
    for rel in folders:   # the list grows while it is read
        (dst / rel).mkdir(parents=True, exist_ok=True)
        with os.scandir(src / rel) as listing:
            names = sorted(e.name for e in listing)
        for n in names:
            f = src / rel / n
            st = os.lstat(f)
            linked = stat.S_ISLNK(st.st_mode) or getattr(st, 'st_reparse_tag', 0) & 0x20000000   # a symlink or a junction
            if stat.S_ISDIR(st.st_mode) and not linked:
                folders.append(rel / n)
                continue
            if not stat.S_ISREG(os.stat(f).st_mode if linked else st.st_mode):
                raise ValueError(f'{f} is no file and no folder of its own (a linked folder?); it cannot be cloned')
            key = (rel / n).as_posix()
            if key in superseded and sha256(f) == superseded[key]:
                continue
            try:
                os.link(f, dst / rel / n)
            except OSError:
                shutil.copy2(f, dst / rel / n)

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('install'); ap.add_argument('packs')
    ap.add_argument('--dry-run', action='store_true'); ap.add_argument('--clone-from')
    a = ap.parse_args(argv)
    install, packs = Path(a.install), Path(a.packs)
    man = json.loads((packs / 'pack-manifest.json').read_text())
    adds = [(rel, u) for rel, u in sorted(man['units'].items())]
    if a.dry_run:
        for rel, u in adds:
            print(f"ADD    {rel}  {u['bytes']} bytes  sha256={u['sha256'][:16]}")
        for rel in man['remove']:
            print(f'REMOVE {rel}')
        print(f"dry run: {len(adds)} adds, {len(man['remove'])} removes")
        return 0
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
    import pak_pin  # noqa: PLC0415  (owner 12-17: pinned game paks are never rewritten)
    try:
        pak_pin.guard_write(f"apply_pack into {install}", install)
    except pak_pin.PakRewriteRefused as exc:
        print(exc)
        return 1
    if man['remove'] and not adds:
        print(f"FAIL   the manifest removes {len(man['remove'])} files and adds no pack that holds them"); return 1
    for rel, u in adds:
        print(f"ADD    {rel}  {u['bytes']} bytes  sha256={u['sha256'][:16]}")
    # Every pack is copied beside its place and checked before the install changes at all; then all packs go in, and only when each one
    # reads back right the first loose file goes. A failure on the way leaves every loose file (loose files override the packs).
    pending = {}
    rel = None
    try:
        for rel, u in adds:
            (install / rel).parent.mkdir(parents=True, exist_ok=True)
            pending[rel] = stage_copy(packs / rel, install / rel, u['sha256'])
        rel = None
        if a.clone_from:
            clone(Path(a.clone_from), install, man['remove'])
        for rel in pending:
            os.replace(pending[rel], install / rel)
        for rel, u in adds:
            if sha256(install / rel) != u['sha256']:
                raise ValueError('sha256 mismatch after copy')
    except (OSError, ValueError) as exc:
        print(f"FAIL   {rel or f'clone of {a.clone_from}'}: {exc}"); return 1
    finally:
        for path in pending.values():
            path.unlink(missing_ok=True)
    added = {Path(rel) for rel, _ in adds}
    removed = kept = missing = stuck = 0
    for rel, digest in man['remove'].items():
        if Path(rel) in added:
            continue   # an earlier pack at the place of a new one: replaced above, not to be removed
        f = install / rel
        try:
            if not stat.S_ISREG(os.stat(f).st_mode):
                missing += 1; continue
            if sha256(f) != digest:
                print(f'KEEP   {rel}  (changed since the pack was built)'); kept += 1; continue
            f.unlink(); removed += 1
        except (FileNotFoundError, NotADirectoryError):
            missing += 1
        except OSError as exc:   # Path.is_file says False here too: the file would count as absent while it still overrides its pack
            print(f'KEEP   {rel}  ({exc})'); stuck += 1
    # prune directories the removals emptied
    for dp, dn, fn in os.walk(install, topdown=False):
        if not dn and not fn and Path(dp) != install:
            try: os.rmdir(dp)
            except OSError: pass
    print(f'applied: {len(adds)} packs added, {removed} removed, {kept} kept (modified), {missing} already absent')
    if stuck:
        print(f'FAIL   {stuck} superseded files could not be read or removed; they still override the packs')
        return 1
    return 0

if __name__ == '__main__':
    sys.exit(main())
