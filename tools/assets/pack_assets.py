#!/usr/bin/env python3
"""Pack MC2 content into modern formats: lossless KTX2 textures (RGBA8, Zstd, full mips), glb meshes kept as glb, one
mc2pak (ZIP container, Zstd entries; the engine's existing container) per mod and one for the loose data/ overrides.

  inventory <install> [--out inventory.json]   every file: kind, format, packed/loose, reading loader
  build     <install> <out-root>               convert + pack; writes <out-root>/pack-manifest.json
  verify    <install> <out-root>               lossless round trip over every converted texture
  gate      <install>                          release gate: lists loose and legacy-format offenders, rc 1 if any

Needs Python 3.14 (compression.zstd, zipfile Zstandard) and numpy + PIL. Deterministic: sorted entries, fixed timestamps.
"""
import sys
if sys.version_info < (3, 14):
    sys.exit("pack_assets: Python 3.14 or newer is required (ZIP Zstandard)")
import argparse, hashlib, json, os, struct, zipfile
from collections import Counter
from compression import zstd
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image

TEX_LEGACY = {'.tga', '.png', '.jpg', '.jpeg', '.bmp'}
MESH_LEGACY = {'.tgl', '.obj', '.fbx', '.3ds', '.dae'}
MESH_MODERN = {'.glb', '.gltf'}
AUDIO_LEGACY = {'.wav', '.mp3', '.ogg'}
# Not asset payload: process, config and tool files a release carries beside the packs.
SYSTEM_EXT = {'.exe', '.dll', '.pdb', '.pyd', '.bat', '.cfg', '.log', '.txt', '.lib', '.py', '.json', '.md', '.sig', '.mc2pak', '.fst'}
SYSTEM_TOP = {'3rdparty', 'tools', 'importer', 'docs', 'editor', 'shaders', 'cache', 'crashes', 'dev_shell_out', 'debug_state', 'paks'}
PACKET_ARCHIVE = '.pak'   # object/mission/sound packet containers: File::open(parent) needs a disk file, so they stay on disk
FIXED_TIME = (2026, 11, 27, 0, 0, 0)
KTX2_MAGIC = b'\xabKTX 20\xbb\r\n\x1a\n'
VK_RGBA8_UNORM = 37

LOADERS = [  # first match wins: (path fragment or None, ext set, loader)
    ('/tgl/', {'.glb', '.gltf'}, 'mclib/assimp_importer.cpp via File (VFS bytes)'),
    ('', {'.tgl'}, 'mclib/tgl.cpp (TG_TypeMultiShape legacy mesh)'),
    ('', TEX_LEGACY | {'.ktx2'}, 'mclib/texture_assets.cpp txmLoad -> RenderCore/KtxLoader.cpp (ktx2) / texture_decode.cpp'),
    ('', {'.wav'}, 'mclib/soundsys.cpp (PCM wav)'),
    ('', {'.fit', '.ini', '.csv', '.abl', '.abi', '.abx', '.lst', '.d3f', '.glyph', '.vpb'}, 'mclib/fitini.cpp / abl / csv readers (data)'),
    ('', {'.mci', '.pmb', '.r32', '.r16f', '.agl', '.txm', '.cookstamp'}, 'mclib/terrain + cooked-cache readers'),
    ('', {'.bik'}, 'mclib/movie via ffmpeg'),
    ('', {'.json'}, 'mod manifest / material JSON readers'),
]

def loader_for(rel, ext):
    low = '/' + rel.lower()
    for frag, exts, name in LOADERS:
        if ext in exts and (not frag or frag in low):
            return name
    return 'other'

def ktx2_info(path):
    try:
        with open(path, 'rb') as f:
            h = f.read(48)
        if h[:12] != KTX2_MAGIC:
            return 'ktx2-invalid'
        fmt, _, w, hh, _, _, _, lv, sc = struct.unpack_from('<IIIIIIIII', h, 12)
        lossless = fmt in (37, 43, 9, 15, 16, 22)
        return f"ktx2 vk{fmt} {'lossless' if lossless else 'lossy-or-basis'} sc{sc} {w}x{hh} mips{lv}"
    except OSError:
        return 'ktx2-unreadable'

def glb_info(path):
    try:
        with open(path, 'rb') as f:
            h = f.read(20)
            if h[:4] != b'glTF':
                return 'glb-invalid'
            n = struct.unpack_from('<I', h, 12)[0]
            j = json.loads(f.read(n))
        return f"glb meshes{len(j.get('meshes', []))} skins{len(j.get('skins', []))} anims{len(j.get('animations', []))} images{len(j.get('images', []))}"
    except Exception as e:
        return f'glb-unreadable {e}'

def system_file(rel, ext):
    top = rel.split('/', 1)[0].lower()
    return ext in SYSTEM_EXT or top in SYSTEM_TOP

def walk(root):
    root = Path(root)
    for dp, dn, fn in os.walk(root):
        dn.sort()
        for n in sorted(fn):
            p = Path(dp) / n
            yield p, p.relative_to(root).as_posix()

def inventory(root, out):
    rows = []
    for p, rel in walk(root):
        ext = p.suffix.lower()
        if system_file(rel, ext) and ext != '.json':
            continue
        if ext == '.json' and not rel.lower().startswith(('data/', 'mods/')):
            continue
        fmt = ext.lstrip('.') or 'none'
        if ext == '.ktx2':
            fmt = ktx2_info(p)
        elif ext == '.glb':
            fmt = glb_info(p)
        rows.append({'path': rel, 'kind': kind_of(ext), 'format': fmt, 'packed': False, 'bytes': p.stat().st_size,
                     'loader': loader_for(rel, ext)})
    # Stock content already inside the FST-derived pak
    pak = Path(root) / 'paks' / 'stock.mc2pak'
    if pak.is_file():
        with zipfile.ZipFile(pak) as z:
            for i in z.infolist():
                ext = Path(i.filename).suffix.lower()
                if i.filename.startswith('mc2pak.'):
                    continue
                rows.append({'path': 'stock.mc2pak:' + i.filename, 'kind': kind_of(ext), 'format': ext.lstrip('.') or 'none',
                             'packed': True, 'bytes': i.file_size, 'loader': loader_for(i.filename, ext)})
    for pk in sorted(Path(root).glob('mods/*/mod.mc2pak')) + sorted(Path(root).glob('paks/loose.mc2pak')):
        with zipfile.ZipFile(pk) as z:
            for i in z.infolist():
                ext = Path(i.filename).suffix.lower()
                if i.filename.startswith('mc2pak.'):
                    continue
                rows.append({'path': pk.relative_to(root).as_posix() + ':' + i.filename, 'kind': kind_of(ext),
                             'format': ktx_or(ext, z, i), 'packed': True, 'bytes': i.file_size, 'loader': loader_for(i.filename, ext)})
    summary = Counter((r['kind'], r['format'].split(' ')[0] if r['kind'] != 'texture' or not r['format'].startswith('ktx2') else r['format'].split(' ')[1] + ' ' + r['format'].split(' ')[2], r['packed']) for r in rows)
    out = Path(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps({'root': str(root), 'files': rows}, indent=0))
    lines = [f"{k[0]:8} {k[1]:28} {'packed' if k[2] else 'loose':6} {n}" for k, n in sorted(summary.items())]
    out.with_suffix('.summary.txt').write_text('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    print(f'{len(rows)} assets; inventory -> {out}')

def ktx_or(ext, z, info):
    if ext == '.ktx2':
        h = z.open(info).read(48)
        fmt, _, w, hh, _, _, _, lv, sc = struct.unpack_from('<IIIIIIIII', h, 12)
        return f"ktx2 vk{fmt} {'lossless' if fmt in (37, 43) else 'lossy-or-basis'} sc{sc} {w}x{hh} mips{lv}"
    return ext.lstrip('.') or 'none'

def kind_of(ext):
    if ext in TEX_LEGACY or ext == '.ktx2': return 'texture'
    if ext in MESH_LEGACY or ext in MESH_MODERN: return 'mesh'
    if ext in AUDIO_LEGACY: return 'audio'
    if ext == '.bik': return 'movie'
    return 'data'

# ---------------------------------------------------------------- texture conversion

def decode_rgba8(path):
    """Source pixels exactly as the engine's decoder presents them: RGBA8, top-left origin."""
    with Image.open(path) as im:
        im.load()
        return np.asarray(im.convert('RGBA'), dtype=np.uint8).copy()

def box_down(a):
    """mc2tex::boxDownsampleRgba8: 2x2 average with +2 rounding, edge clamp (texture_decode.cpp)."""
    h, w = a.shape[:2]
    dw, dh = max(1, w >> 1), max(1, h >> 1)
    ys = np.arange(dh) * 2; xs = np.arange(dw) * 2
    y0 = np.minimum(ys, h - 1); y1 = np.minimum(y0 + 1, h - 1)
    x0 = np.minimum(xs, w - 1); x1 = np.minimum(x0 + 1, w - 1)
    s = (a[y0][:, x0].astype(np.uint32) + a[y0][:, x1] + a[y1][:, x0] + a[y1][:, x1] + 2) // 4
    return s.astype(np.uint8)

def mip_chain(a):
    levels = [a]
    while levels[-1].shape[0] > 1 or levels[-1].shape[1] > 1:
        levels.append(box_down(levels[-1]))
    return levels

def build_ktx2(levels, srgb=False):
    """Lossless KTX2: VK_FORMAT_R8G8B8A8_UNORM/SRGB, Zstd supercompression, the given mip chain (mip0 first)."""
    a = levels[0]
    raws = [l.tobytes() for l in levels]
    comp = [zstd.compress(r, level=9) for r in raws]
    # KHR basic data format descriptor: RGBA8 UNORM, linear transfer, straight alpha (the engine ignores the DFD; tools read it)
    block = struct.pack('<IHH', 0, 2, 88)             # vendorId/descriptorType, versionNumber, descriptorBlockSize
    block += bytes([1, 1, 1, 0])                      # colorModel RGBSDA, primaries BT709, transfer LINEAR, flags straight alpha
    block += bytes([0, 0, 0, 0])                      # texelBlockDimension 1x1x1x1 (stored minus one)
    block += bytes([4, 0, 0, 0, 0, 0, 0, 0])          # bytesPlane0 = 4
    for ch, ct in enumerate((0, 1, 2, 15)):           # R, G, B, A samples
        block += struct.pack('<HBB4BII', ch * 8, 7, ct, 0, 0, 0, 0, 0, 255)
    dfd = struct.pack('<I', 4 + len(block)) + block
    kvd = b''
    header_len = 80 + 24 * len(levels)
    dfd_off = header_len
    kvd_off = dfd_off + len(dfd)
    data_off = (kvd_off + len(kvd) + 7) & ~7
    offs = []
    cur = data_off
    # KTX2 stores levels smallest-first on disk; the level index stays mip0-first
    layout = {}
    for i in reversed(range(len(levels))):
        cur = (cur + 7) & ~7
        layout[i] = cur
        cur += len(comp[i])
    index = b''.join(struct.pack('<QQQ', layout[i], len(comp[i]), len(raws[i])) for i in range(len(levels)))
    h, w = a.shape[:2]
    head = KTX2_MAGIC + struct.pack('<IIIIIIII', 43 if srgb else VK_RGBA8_UNORM, 1, w, h, 0, 0, 1, len(levels)) + struct.pack('<I', 2)
    head += struct.pack('<IIII', dfd_off, len(dfd), kvd_off, len(kvd)) + struct.pack('<QQ', 0, 0)
    out = bytearray(head + index + dfd + kvd)
    out += b'\0' * (data_off - len(out))
    for i in reversed(range(len(levels))):
        out += b'\0' * (layout[i] - len(out))
        out += comp[i]
    return bytes(out)

DXGI = {141: 83, 145: 98, 146: 99}   # KTX2 vkFormat -> DXGI (BC5 UNORM, BC7 UNORM, BC7 SRGB), decoded through Pillow's BCn decoder

def read_ktx2_levels(data):
    """(vkFormat, supercompression, width, height, [raw level bytes, mip0 first]) of a stored or Zstd KTX2."""
    assert data[:12] == KTX2_MAGIC
    fmt, ts, w, h, d, layers, faces, lv, sc = struct.unpack_from('<IIIIIIIII', data, 12)
    assert d == 0 and layers <= 1 and faces == 1 and sc in (0, 2), f'unsupported ktx2 (sc{sc} layers{layers} faces{faces})'
    out = []
    for i in range(max(lv, 1)):
        off, clen, rlen = struct.unpack_from('<QQQ', data, 80 + 24 * i)
        raw = data[off:off + clen]
        out.append(zstd.decompress(raw) if sc == 2 else raw)
    return fmt, sc, w, h, out

def decode_bc_level(fmt, w, h, raw):
    import io
    hdr = b'DDS ' + struct.pack('<7I', 124, 0x1007, h, w, 0, 0, 0) + b'\x00' * 44 + struct.pack('<2I4s5I', 32, 4, b'DX10', 0, 0, 0, 0, 0) + struct.pack('<5I', 0x1000, 0, 0, 0, 0)
    hdr += struct.pack('<5I', DXGI[fmt], 3, 0, 1, 0)
    with Image.open(io.BytesIO(hdr + raw)) as im:
        im.load()
        a = np.asarray(im.convert('RGBA'), dtype=np.uint8).copy()
    if fmt == 141:
        a[..., 2] = 0
        a[..., 3] = 255
    return a

def ktx2_to_levels(data):
    """Level arrays (RGBA8, the engine's decoded view) of a KTX2 sidecar, plus its sRGB flag; None for HDR / Basis / unsupported."""
    fmt, sc, w, h, raws = read_ktx2_levels(data)
    if fmt in (37, 43):
        return [np.frombuffer(r, np.uint8).reshape(max(1, h >> i), max(1, w >> i), 4) for i, r in enumerate(raws)], fmt == 43
    if fmt in DXGI:
        return [decode_bc_level(fmt, max(1, w >> i), max(1, h >> i), r) for i, r in enumerate(raws)], fmt == 146
    return None

def levels_of_ktx2(data):
    """Level arrays (mip0 first) and sRGB flag of a ktx2 as the engine decodes it; None when not representable as RGBA8."""
    return ktx2_to_levels(data)

def convert_one(args):
    """('src'|'ktx2', source path, dest path) -> (sha256 of every decoded level, sha256 of the new ktx2, bytes), or None to keep as is."""
    try:
        return _convert(args)
    except Exception as e:   # an undecodable source (truncated file) stays as it is and is reported by the gate
        print(f'SKIP {args[1]}: {e}', flush=True)
        return None

def _convert(args):
    kind, src, dst = args
    if kind == 'src':
        levels, srgb = mip_chain(decode_rgba8(src)), False
    else:
        r = levels_of_ktx2(Path(src).read_bytes())
        if r is None:
            return None
        levels, srgb = r
    data = build_ktx2(levels, srgb)
    Path(dst).parent.mkdir(parents=True, exist_ok=True)
    Path(dst).write_bytes(data)
    h = hashlib.sha256()
    for l in levels:
        h.update(l.tobytes())
    return h.hexdigest(), hashlib.sha256(data).hexdigest(), len(data)

# Converted: textures read through the KTX2 sidecar loader (mclib/texture_assets.cpp): object, mech and vehicle atlases.
CONVERT_PREFIX = 'data/tgl/'

def convertible(key):
    return key.lower().startswith(CONVERT_PREFIX)

# ---------------------------------------------------------------- packing

def sha256_file(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for c in iter(lambda: f.read(1 << 20), b''):
            h.update(c)
    return h.hexdigest()

def pack_zip(out, members, unit):
    """members: sorted list of (key, source Path). Deterministic mc2pak: ZIP64 + Zstandard entries (method 93), first entry the
    stored mc2pak.json manifest the engine's PakZip requires. A pack of loose content has one synthetic source named for its unit
    (no FST TOC to hash-bind to), carried in every entry's comment."""
    out = Path(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    name = unit.lower().replace('/', '_')
    manifest = {'format': 1, 'sources': [{'name': name, 'size': 0, 'toc_hash': '0' * 16, 'entries': len(members)}]}
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_ZSTANDARD, compresslevel=3, allowZip64=True) as z:
        z.comment = b'MechCommander 2 asset pack (ZIP container, Zstandard entries). Packed by tools/assets/pack_assets.py.'
        mi = zipfile.ZipInfo('mc2pak.json', (1980, 1, 1, 0, 0, 0))
        mi.compress_type = zipfile.ZIP_STORED
        mi.external_attr = 0o100644 << 16
        z.writestr(mi, json.dumps(manifest, separators=(',', ':')).encode())
        for key, src in members:
            zi = zipfile.ZipInfo(key, (1980, 1, 1, 0, 0, 0))
            zi.compress_type = zipfile.ZIP_ZSTANDARD
            zi.external_attr = 0o100644 << 16
            zi.comment = name.encode('utf-8')
            with open(src, 'rb') as f:
                z.writestr(zi, f.read())

def pack_units(root):
    """(unit name, pack path relative to the install, [ (rel path, key within pack) ])"""
    root = Path(root)
    units = {}
    for p, rel in walk(root):
        low = rel.lower()
        ext = p.suffix.lower()
        if ext == PACKET_ARCHIVE:
            continue   # already a packed archive; the engine opens its packets through the file's own descriptor
        if low.startswith('mods/'):
            parts = rel.split('/')
            if len(parts) < 3:
                continue
            mod, inner = parts[1], '/'.join(parts[2:])
            if inner.lower() == 'mod.json' or inner.lower().startswith(('.', 'content/')) and False:
                continue
            if not inner.lower().startswith('data/'):
                continue   # mod payload outside data/ (content/, docs, manifests) is not engine-loaded content
            units.setdefault((mod, f'mods/{mod}/mod.mc2pak'), []).append((rel, inner))
        elif low.startswith('data/'):
            units.setdefault(('data', 'paks/loose.mc2pak'), []).append((rel, rel))
    return units

def build(root, out_root, jobs=4):
    root, out_root = Path(root), Path(out_root)
    units = pack_units(root)
    manifest = {'schema': 'mc2-pack-manifest/1', 'units': {}, 'converted': {}, 'kept_ktx2': [], 'remove': {}}
    work, staged = [], {}
    stage = out_root / '_stage'
    for (name, pakrel), files in sorted(units.items()):
        keys = {k.lower() for _, k in files}
        for rel, key in files:
            ext = Path(rel).suffix.lower()
            if not convertible(key):
                continue
            stem = key.rsplit('.', 1)[0]
            if ext in TEX_LEGACY and stem.lower() + '.ktx2' not in keys:
                work.append(('src', root / rel, stage / (rel.rsplit('.', 1)[0] + '.ktx2')))
                staged[rel] = work[-1][2]
            elif ext == '.ktx2':
                work.append(('ktx2', root / rel, stage / rel))
                staged[rel] = work[-1][2]
    with ProcessPoolExecutor(jobs) as ex:
        results = list(ex.map(convert_one, work, chunksize=16))
    conv = {s.relative_to(root).as_posix(): r for (_, s, _), r in zip(work, results)}
    for (name, pakrel), files in sorted(units.items()):
        members = []
        keys = {k.lower() for _, k in files}
        for rel, key in sorted(files, key=lambda t: t[1].lower()):
            ext = Path(rel).suffix.lower()
            r = conv.get(rel)
            if rel in staged and r is not None:
                k2 = key.rsplit('.', 1)[0] + '.ktx2'
                manifest['converted'][rel] = {'ktx2': f'{pakrel}:{k2}', 'pixels_sha256': r[0], 'ktx2_sha256': r[1]}
                members.append((k2, staged[rel]))
            elif ext in TEX_LEGACY and convertible(key) and key.rsplit('.', 1)[0].lower() + '.ktx2' in keys:
                manifest['converted'][rel] = {'dropped_for': key.rsplit('.', 1)[0] + '.ktx2'}   # the sidecar the engine renders wins
            else:
                if ext == '.ktx2':
                    manifest['kept_ktx2'].append(rel)
                members.append((key, root / rel))
            manifest['remove'][rel] = sha256_file(root / rel)   # apply_pack deletes a superseded file only when it still has this hash
        members.sort(key=lambda t: t[0].lower())
        pk = out_root / pakrel
        pack_zip(pk, members, name)
        manifest['units'][pakrel] = {'sha256': sha256_file(pk), 'bytes': pk.stat().st_size, 'files': len(members)}
        print(f'packed {pakrel}: {len(members)} files, {pk.stat().st_size >> 20} MB')
    manifest['remove'] = dict(sorted(manifest['remove'].items()))
    (out_root / 'pack-manifest.json').write_text(json.dumps(manifest, indent=0))
    import shutil
    shutil.rmtree(stage, ignore_errors=True)

def verify(root, out_root):
    """Round trip: every converted texture decodes (KTX2 Zstd -> RGBA8 levels) to exactly the source pixels the engine sees."""
    root, out_root = Path(root), Path(out_root)
    man = json.loads((out_root / 'pack-manifest.json').read_text())
    bad = n = 0
    zips = {}
    for rel, c in sorted(man['converted'].items()):
        if 'ktx2' not in c:
            continue
        pakrel, key = c['ktx2'].split(':', 1)
        z = zips.get(pakrel) or zips.setdefault(pakrel, zipfile.ZipFile(out_root / pakrel))
        data = z.read(key)
        fmt, sc, w, h, raws = read_ktx2_levels(data)
        ok = fmt in (37, 43) and sc == 2
        if rel.lower().endswith('.ktx2'):
            ref, _ = levels_of_ktx2((root / rel).read_bytes())
        else:
            ref = mip_chain(decode_rgba8(root / rel))
        ok = ok and len(ref) == len(raws) and all(r.tobytes() == x for r, x in zip(ref, raws))
        if not ok:
            print('MISMATCH', rel); bad += 1
        n += 1
    print(f'verify: {n} textures, {bad} mismatches')
    return 1 if bad else 0

# ---------------------------------------------------------------- release gate

# Known gaps: packed but not yet in a modern format, because the loader reads the legacy bytes itself. Each entry is a reported debt
# (counted in the gate output), never silently accepted; --strict fails on them too.
KNOWN_LEGACY = {
    'legacy-texture': 'UI sheets (TGA/PNG header logic), terrain overlay/mask raw TGA readers, mission previews: loader reads the legacy bytes',
    'ktx2-not-lossless': 'BC6H HDR skies and BC5/BC7 prop-material arrays: consumers upload the block format verbatim',
    'stock-legacy-texture': 'stock.mc2pak mirrors the FST archives (hash-bound to them); its data/tgl TGAs are not re-encoded yet',
    'scratch-temp': 'data/tgl/_aoktxtmp: leftover cook scratch in the owner install; should be deleted, not shipped',
    'legacy-mesh': 'stock .tgl meshes: no glb exporter + importer round trip for the TG_MultiShape format yet',
}

def gate(root, strict=False):
    """Release gate. Offenders: engine-loaded content loose on disk, and legacy-format content inside packs. Known-legacy categories
    are listed with counts and pass unless --strict. rc 1 on any unknown offender (or any offender with --strict)."""
    root = Path(root)
    offenders = []
    for p, rel in walk(root):
        low = rel.lower()
        ext = p.suffix.lower()
        if not low.startswith(('data/', 'mods/')):
            continue
        if low.startswith('mods/'):
            parts = rel.split('/', 2)
            if len(parts) < 3 or not parts[2].lower().startswith('data/'):
                continue   # mod manifests and non-data payload
        if ext != PACKET_ARCHIVE:
            offenders.append((rel, 'loose'))
    for pk in sorted(root.glob('mods/*/mod.mc2pak')) + sorted(root.glob('paks/*.mc2pak')):
        rp = pk.relative_to(root).as_posix()
        with zipfile.ZipFile(pk) as z:
            for i in z.infolist():
                ext = Path(i.filename).suffix.lower()
                name = f'{rp}:{i.filename}'
                if '/_aoktxtmp/' in '/' + i.filename.lower():
                    offenders.append((name, 'scratch-temp'))
                    continue
                if ext in TEX_LEGACY:
                    offenders.append((name, 'stock-legacy-texture' if rp == 'paks/stock.mc2pak' else 'legacy-texture'))
                elif ext == '.ktx2':
                    fmt, ts, w, hh, d, ly, fc, lv, sc = struct.unpack_from('<IIIIIIIII', z.open(i).read(48), 12)
                    if fmt not in (37, 43) or sc != 2:
                        offenders.append((name, 'ktx2-not-lossless'))
                elif ext in MESH_LEGACY:
                    offenders.append((name, 'legacy-mesh'))
    unknown = [(n, k) for n, k in offenders if k not in KNOWN_LEGACY or '/data/tgl/' in '/' + n.split(':', 1)[-1].lower()
               and k not in ('legacy-mesh', 'stock-legacy-texture', 'scratch-temp')]
    shown = unknown if not strict else offenders
    for n, k in shown[:200]:
        print(f'OFFENDER {k}: {n}')
    if len(shown) > 200:
        print(f'... {len(shown) - 200} more')
    by = Counter(k for _, k in offenders)
    for k, n in sorted(by.items()):
        print(f'  {k}: {n}' + (f'  (known: {KNOWN_LEGACY[k]})' if k in KNOWN_LEGACY else ''))
    print(f'gate: {len(unknown)} unknown offenders, {len(offenders)} total' + (' (strict)' if strict else ''))
    return 1 if (offenders if strict else unknown) else 0

def selftest():
    """Synthetic install: the gate fails on loose legacy textures, passes once packed, and the round trip is exact."""
    import tempfile, subprocess, shutil
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        src, packs, dst = td / 'src', td / 'packs', td / 'dst'
        rng = np.random.default_rng(7)
        (src / 'data/tgl/128').mkdir(parents=True)
        (src / 'mods/m/data/tgl').mkdir(parents=True)
        Image.fromarray(rng.integers(0, 255, (6, 10, 4), dtype=np.uint8), 'RGBA').save(src / 'data/tgl/128/a.tga')
        Image.fromarray(rng.integers(0, 255, (8, 8, 3), dtype=np.uint8), 'RGB').save(src / 'mods/m/data/tgl/b.png')
        (src / 'mods/m/mod.json').write_text('{}')
        (src / 'data/x.ini').write_text('a')
        assert gate(src) == 1, 'gate must fail on loose content'
        build(src, packs, 1)
        assert verify(src, packs) == 0
        here = Path(__file__).resolve().parent / 'apply_pack.py'
        assert subprocess.call([sys.executable, str(here), str(dst), str(packs), '--clone-from', str(src)]) == 0
        assert gate(dst) == 0, 'gate must pass on the packed install'
        assert not (dst / 'data/tgl/128/a.tga').exists() and (dst / 'paks/loose.mc2pak').is_file()
        assert (src / 'data/tgl/128/a.tga').is_file(), 'the source install is untouched'
    print('selftest: PASS')
    return 0

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('inventory'); p.add_argument('install'); p.add_argument('--out', default='inventory.json')
    p = sub.add_parser('build'); p.add_argument('install'); p.add_argument('out_root'); p.add_argument('-j', type=int, default=4)
    p = sub.add_parser('verify'); p.add_argument('install'); p.add_argument('out_root')
    sub.add_parser('selftest')
    p = sub.add_parser('gate'); p.add_argument('install'); p.add_argument('--strict', action='store_true')
    a = ap.parse_args(argv)
    if a.cmd == 'inventory': inventory(a.install, a.out); return 0
    if a.cmd == 'build': build(a.install, a.out_root, a.j); return 0
    if a.cmd == 'selftest': return selftest()
    if a.cmd == 'verify': return verify(a.install, a.out_root)
    return gate(a.install, a.strict)

if __name__ == '__main__':
    sys.exit(main())
