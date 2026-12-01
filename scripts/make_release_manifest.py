#!/usr/bin/env python3
"""Build local release parts from a deployed install; never publish anything.

MC2_RELEASE_SIGNING_KEY names an external PEM Ed25519 private key. Parts are
byte slices, including for mc2pak files: reassemble before opening with the game.
Requires Python 3.14 and cryptography (for Ed25519).
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import sys
import zipfile

from cryptography.hazmat.primitives.serialization import load_pem_private_key
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

import make_playtest_package as package
import release_asset_guard as guard
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.assets.pack_assets import packable

PART_BYTES = 19 * 1024**3 // 10
CAMPAIGNS = ('exodus-dca4afc8', 'desert-fox-478ca2f8')
COMPAT = {'compat-core', 'mc2x-compat', 'mco-compat'}
PLAYER = {'options.cfg', 'launcher_env.json', 'editor_recent.txt', 'imgui.ini'}


def selected_files(source):
    """Use deploy ownership plus loose native assets, and campaign dependencies only."""
    permissions = json.loads(package.PERMISSIONS.read_text())
    mods, pending = set(), list(CAMPAIGNS)
    while pending:
        mod = pending.pop()
        if mod in mods:
            continue
        if mod not in COMPAT and (mod not in permissions or permissions[mod].get('bundle') is False):
            raise ValueError(f'unapproved campaign dependency: {mod}')
        manifest = package.safe_path(source, f'mods/{mod}/mod.json')
        if not manifest.is_file():
            raise ValueError(f'missing campaign/dependency: {mod}')
        record = json.loads(manifest.read_text())
        if record['id'] != mod:
            raise ValueError(f'mod id mismatch: {mod}')
        mods.add(mod)
        pending.extend(record.get('dependencies', []))
    credits = []
    for mod in sorted(mods - COMPAT):
        credits.extend(package.verified_credits(source, mod, permissions[mod]))
    with (source / '.deployed_manifest.csv').open(newline='', encoding='utf-8') as stream:
        if next(csv.reader(stream)) != ['manifest_version', 'v1']:
            raise ValueError('unsupported deploy manifest')
        owned = {r['relpath']: r for r in csv.DictReader(stream)}
    candidates = set(owned)
    candidates.update(rel for rel in package.STOCK_ROOT if (source / rel).is_file())
    for folder in ('data', 'assets', 'paks', *(f'mods/{m}' for m in sorted(mods))):
        candidates.update(p.relative_to(source).as_posix() for p in (source / folder).rglob('*') if p.is_file())
    packed = set()
    for rel in sorted(candidates):
        if rel.startswith('paks/') and rel.endswith('.mc2pak'):
            with zipfile.ZipFile(package.safe_path(source, rel)) as archive:
                packed.update(n.lower() for n in archive.namelist())
    files = []
    for rel in sorted(candidates):
        parts = Path(rel).parts
        if (rel.lower() in PLAYER or parts[0].startswith('.') or
                parts[0] in {'saved_bookmarks', 'saves'} or
                (parts[0] == 'mods' and (len(parts) < 3 or parts[1] not in mods))):
            continue
        is_pack = rel.startswith('paks/') and rel.endswith(('.mc2pak', 'pack-manifest.json'))
        if (not is_pack and package.excluded(rel)) or package.bt2018_extractor_only(rel):
            continue
        if packable(rel) and rel.lower() in packed:
            continue
        path = package.safe_path(source, rel)
        if (source / rel).is_symlink() or not path.is_file():
            raise ValueError(f'missing or linked payload: {rel}')
        digest = package.sha256(path)
        if rel in owned and digest != owned[rel]['sha256']:
            raise ValueError(f'deploy hash mismatch: {rel}')
        files.append((rel, path))
    files.extend((f'credits/{destination}', path) for path, destination, _ in credits)
    return sorted(files), sorted(mods)


def inspect_file(rel, path):
    # mc2pak is a ZIP container. Scan its decompressed members, never opaque
    # compressed bytes or raw slices (which would hide foreign asset signatures).
    if path.suffix == '.mc2pak':
        violations = guard.scan(path)
        with zipfile.ZipFile(path) as archive:
            for name in archive.namelist():
                package.safe_path(Path('/payload'), name)
                if package.hard_denied(name) or package.bt2018_extractor_only(name):
                    violations.append(f'{rel}: forbidden member: {name}')
    else:
        with path.open('rb') as stream:
            violations = guard._inspect(rel, stream, reject_archives=True)
    if violations:
        raise ValueError('\n'.join(violations))


def loose_summary(files):
    groups = {}
    for rel, path in files:
        if not rel.startswith(('data/', 'mods/')):
            continue
        if rel.startswith('mods/'):
            kind = 'campaigns and compatibility content'
        elif rel.startswith('data/missions/'):
            kind = 'missions and beauty sidecars'
        elif rel.startswith('data/model_overrides/'):
            kind = 'model overrides and tree detail textures'
        elif path.suffix.lower() in {'.bik', '.mp4', '.avi', '.webm'}:
            kind = 'movies (FFmpeg native paths)'
        else:
            kind = 'tuning, strings, UI catalogs and other loose data'
        row = groups.setdefault(kind, {'files': 0, 'bytes': 0})
        row['files'] += 1
        row['bytes'] += path.stat().st_size
    return groups


def build(files, out, version, build_sha, key, *, part_bytes=PART_BYTES, mods=()):
    if not isinstance(key, Ed25519PrivateKey):
        raise ValueError('signing key must be Ed25519')
    if not 0 < part_bytes <= PART_BYTES:
        raise ValueError('invalid part size')
    if out.exists():
        raise ValueError('output must be a new directory')
    names = [rel.casefold() for rel, _ in files]
    if len(names) != len(set(names)):
        raise ValueError('duplicate payload paths')
    for rel, path in files:
        package.safe_path(out, rel)
        inspect_file(rel, path)
    summary = loose_summary(files)
    out.mkdir(parents=True)
    manifest = {'version': version, 'build_sha': build_sha, 'mods': list(mods),
                'loose_classes': summary, 'files': [], 'parts': []}
    target, part_row, part_hash = None, None, None
    try:
        for rel, path in files:
            digest, offset, spans = hashlib.sha256(), 0, []
            with path.open('rb') as stream:
                while chunk := stream.read(min(1024 * 1024, part_bytes - part_row['bytes']
                                              if target else part_bytes)):
                    if target is None:
                        name = f'payload-{len(manifest["parts"]):04d}.part'
                        target = (out / name).open('xb')
                        part_row = {'name': name, 'bytes': 0}
                        part_hash = hashlib.sha256()
                        manifest['parts'].append(part_row)
                    span = {'name': part_row['name'], 'offset': offset,
                            'part_offset': part_row['bytes'], 'bytes': 0}
                    while chunk:
                        target.write(chunk)
                        part_hash.update(chunk)
                        digest.update(chunk)
                        span['bytes'] += len(chunk)
                        offset += len(chunk)
                        part_row['bytes'] += len(chunk)
                        if part_row['bytes'] == part_bytes:
                            target.close()
                            target = None
                            part_row['sha256'] = part_hash.hexdigest()
                            break
                        chunk = stream.read(min(1024 * 1024, part_bytes - part_row['bytes']))
                    spans.append(span)
            manifest['files'].append({'path': rel, 'bytes': offset, 'sha256': digest.hexdigest(), 'parts': spans})
    finally:
        if target is not None:
            target.close()
            part_row['sha256'] = part_hash.hexdigest()
    raw = (json.dumps(manifest, sort_keys=True, indent=2) + '\n').encode()
    (out / 'manifest.json').write_bytes(raw)
    (out / 'manifest.json.sig').write_bytes(key.sign(raw))
    verify(out, key.public_key())
    lines = ['MC2 release ' + version, 'Build: ' + build_sha,
             'Reassemble byte-split parts before use; keep paks AND loose data.',
             'Native-path readers require these loose file classes:']
    lines.extend(f'{kind}: {row["files"]} files, {row["bytes"]} bytes' for kind, row in summary.items())
    lines.append(f'Total loose data/mods: {sum(r["bytes"] for r in summary.values())} bytes')
    (out / 'release-notes.txt').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    return manifest


def verify(out, public_key):
    """Verify signature and streamed byte reassembly against every recorded hash."""
    raw = (out / 'manifest.json').read_bytes()
    public_key.verify((out / 'manifest.json.sig').read_bytes(), raw)
    manifest = json.loads(raw)
    sizes = {}
    for part in manifest['parts']:
        path = package.safe_path(out, part['name'])
        if path.stat().st_size != part['bytes'] or not 0 < part['bytes'] <= PART_BYTES:
            raise ValueError('part size mismatch')
        if package.sha256(path) != part['sha256']:
            raise ValueError('part sha256 mismatch')
        sizes[part['name']] = part['bytes']
    for row in manifest['files']:
        digest, offset = hashlib.sha256(), 0
        for part in row['parts']:
            path = package.safe_path(out, part['name'])
            if (part['offset'] != offset or part['part_offset'] < 0 or part['bytes'] <= 0 or
                    part['part_offset'] + part['bytes'] > sizes[part['name']]):
                raise ValueError('part size/offset mismatch')
            with path.open('rb') as stream:
                stream.seek(part['part_offset'])
                remaining = part['bytes']
                while remaining:
                    chunk = stream.read(min(1024 * 1024, remaining))
                    if not chunk:
                        raise ValueError('truncated part')
                    digest.update(chunk)
                    offset += len(chunk)
                    remaining -= len(chunk)
        if offset != row['bytes'] or digest.hexdigest() != row['sha256']:
            raise ValueError('reassembly sha256 mismatch')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--version', required=True)
    args = parser.parse_args()
    if args.out.resolve().is_relative_to(args.source.resolve()):
        raise ValueError('output must be outside the source install')
    head = package.clean_head()
    files, mods = selected_files(args.source)
    key_path = os.environ.get('MC2_RELEASE_SIGNING_KEY')
    if not key_path:
        raise ValueError('MC2_RELEASE_SIGNING_KEY must name an external PEM Ed25519 key')
    if Path(key_path).resolve().is_relative_to(package.REPOSITORY.resolve()):
        raise ValueError('signing key must be outside the repository')
    key = load_pem_private_key(Path(key_path).read_bytes(), password=None)
    manifest = build(files, args.out, args.version, head, key, mods=mods)
    print(f'PASS: {len(files)} files, {sum(r["bytes"] for r in manifest["files"])} payload bytes; signature and reassembly verified')


if __name__ == '__main__':
    main()
