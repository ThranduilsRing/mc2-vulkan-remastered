#!/usr/bin/env python3
"""Swap an install to packed content from a pack_assets.py build.

  apply_pack.py <install> <packs-dir> [--dry-run] [--clone-from SRC]

Adds each pack (paks/loose.mc2pak, mods/<id>/mod.mc2pak) and removes the loose / legacy files it supersedes. Every removal is
sha256-checked against the manifest (a file that changed since the pack was built is kept and reported); every added pack is
sha256-verified after the copy. --dry-run lists every add and remove and changes nothing. --clone-from first makes <install> a
hardlink clone of SRC (same drive; no extra space), so the source install stays untouched.
"""
import argparse, hashlib, json, os, shutil, sys, tempfile
from pathlib import Path

def sha256(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for c in iter(lambda: f.read(1 << 20), b''):
            h.update(c)
    return h.hexdigest()


def atomic_copy(src, dst, digest=None):
    """Publish a private inode; an install may share the old inode with its seed."""
    dst = Path(dst)
    with tempfile.NamedTemporaryFile(dir=dst.parent, delete=False) as stream:
        pending = Path(stream.name)
    try:
        shutil.copyfile(src, pending)
        if digest is not None and sha256(pending) != digest:
            raise ValueError(f'{dst}: sha256 mismatch before replacement')
        os.replace(pending, dst)
    finally:
        pending.unlink(missing_ok=True)

def clone(src, dst, superseded=None):
    """Copy (or hardlink, same drive) src to dst, leaving out every file the packs supersede whose sha256 still matches the manifest."""
    superseded = superseded or {}
    for dp, dn, fn in os.walk(src):
        rel = Path(dp).relative_to(src)
        (dst / rel).mkdir(parents=True, exist_ok=True)
        for n in fn:
            key = (rel / n).as_posix()
            if key in superseded and sha256(Path(dp) / n) == superseded[key]:
                continue
            try:
                os.link(Path(dp) / n, dst / rel / n)
            except OSError:
                shutil.copy2(Path(dp) / n, dst / rel / n)

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('install'); ap.add_argument('packs')
    ap.add_argument('--dry-run', action='store_true'); ap.add_argument('--clone-from')
    a = ap.parse_args(argv)
    install, packs = Path(a.install), Path(a.packs)
    man = json.loads((packs / 'pack-manifest.json').read_text())
    if not a.dry_run:
        sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
        import pak_pin  # noqa: PLC0415  (owner 12-17: pinned game paks are never rewritten)
        try:
            pak_pin.guard_write(f"apply_pack into {install}", install)
        except pak_pin.PakRewriteRefused as exc:
            print(exc)
            return 1
        if a.clone_from:
            clone(Path(a.clone_from), install, man['remove'])
    adds = [(rel, u) for rel, u in sorted(man['units'].items())]
    for rel, u in adds:
        print(f"ADD    {rel}  {u['bytes']} bytes  sha256={u['sha256'][:16]}")
    if a.dry_run:
        for rel in man['remove']:
            print(f'REMOVE {rel}')
        print(f"dry run: {len(adds)} adds, {len(man['remove'])} removes")
        return 0
    # every pack is copied and checked before the first loose file goes
    for rel, u in adds:
        dst = install / rel
        try:
            dst.parent.mkdir(parents=True, exist_ok=True)
            atomic_copy(packs / rel, dst, u['sha256'])
            if sha256(dst) != u['sha256']:
                print(f'FAIL   {rel}: sha256 mismatch after copy'); return 1
        except (OSError, ValueError) as exc:
            print(f'FAIL   {rel}: {exc}'); return 1
    removed = kept = missing = 0
    for rel, digest in man['remove'].items():
        f = install / rel
        if not f.is_file():
            missing += 1; continue
        if sha256(f) != digest:
            print(f'KEEP   {rel}  (changed since the pack was built)'); kept += 1; continue
        f.unlink(); removed += 1
    # prune directories the removals emptied
    for dp, dn, fn in os.walk(install, topdown=False):
        if not dn and not fn and Path(dp) != install:
            try: os.rmdir(dp)
            except OSError: pass
    print(f'applied: {len(adds)} packs added, {removed} removed, {kept} kept (modified), {missing} already absent')
    return 0

if __name__ == '__main__':
    sys.exit(main())
