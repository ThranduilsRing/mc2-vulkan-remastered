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
import argparse, hashlib, json, os, re, shutil, struct, tempfile, threading, zipfile
from collections import Counter
from compression import zstd
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor
from pathlib import Path
from contextlib import ExitStack, nullcontext
from urllib.parse import unquote
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from deploy_payload import pak_cache_entry

import numpy as np
from PIL import Image

PNG_MAGIC = bytes([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a])
TEX_LEGACY = {'.tga', '.png', '.jpg', '.jpeg', '.bmp'}
MESH_LEGACY = {'.tgl', '.obj', '.fbx', '.3ds', '.dae'}
MESH_MODERN = {'.glb', '.gltf'}
AUDIO_LEGACY = {'.wav', '.mp3', '.ogg'}
# Not asset payload: process, config and tool files a release carries beside the packs.
SYSTEM_EXT = {'.exe', '.dll', '.pdb', '.pyd', '.bat', '.cfg', '.log', '.txt', '.lib', '.py', '.json', '.md', '.sig', '.mc2pak', '.fst'}
SYSTEM_TOP = {'3rdparty', 'tools', 'importer', 'docs', 'editor', 'shaders', 'cache', 'crashes', 'dev_shell_out', 'debug_state', 'paks'}
PACKET_ARCHIVE = '.pak'   # object/mission/sound packet containers; File::open(parent) reads children of a pack member from its RAM image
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

def build_ktx2(levels, srgb=False, kvd=b''):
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

class Unsupported(Exception):
    pass

def load_source(path_or_bytes, ext):
    """Lossless source -> (RGBA8 array, marker 'kind n desc'). The marker lets the engine rebuild the legacy TGA / PNG bytes (same
    pixels, same channel count and row order) for the readers that still parse those formats. Refuses what it cannot reproduce."""
    import io
    raw = path_or_bytes if isinstance(path_or_bytes, bytes) else Path(path_or_bytes).read_bytes()
    if ext == '.tga' and raw[:8] == PNG_MAGIC:
        ext = '.png'   # a PNG file named .tga (data/art/mcl_menu_*): kept as a PNG at that key
    if ext == '.tga':
        if len(raw) < 18:
            raise Unsupported('truncated tga')
        typ, bpp, desc = raw[2], raw[16], raw[17]
        gray = typ in (3, 11) and bpp == 8   # 8-bit grayscale masks: stored as RGBA8 with R = G = B, rebuilt as 8-bit TGA
        if not (typ in (2, 10) and bpp in (24, 32) or gray) or desc & 0x10:
            raise Unsupported(f'tga type{typ} bpp{bpp} desc{desc:#x}')
        marker = f'tga {bpp} {desc}'
    with Image.open(io.BytesIO(raw)) as im:
        im.load()
        if ext == '.png':
            if im.mode in ('RGB', 'L') or (im.mode == 'P' and 'transparency' not in im.info):
                marker = 'png 3 0'
            elif im.mode in ('RGBA', 'LA') or im.mode == 'P':
                marker = 'png 4 0'
            else:
                raise Unsupported(f'png mode {im.mode}')
        elif ext in ('.jpg', '.jpeg'):
            marker = 'jpg 3 0'
        elif ext != '.tga':
            raise Unsupported(ext)
        a = np.asarray(im.convert('RGBA'), dtype=np.uint8).copy()
    return a, marker

def kvd_for(marker):
    kv = b'MC2SRC\0' + marker.encode() + b'\0'
    return struct.pack('<I', len(kv)) + kv + b'\0' * (-len(kv) % 4)

def psnr(a, b, channels):
    d = a[..., :channels].astype(np.float64) - b[..., :channels].astype(np.float64)
    mse = float((d * d).mean())
    return 99.0 if mse == 0 else 10 * np.log10(255.0 * 255.0 / mse)

def sidecar_agrees(rgba, sidecar_bytes, floor):
    """True when the (lossy or lossless) sidecar is the same picture as the source: same size and PSNR over its channels >= floor."""
    r = ktx2_to_levels(sidecar_bytes)
    if r is None:
        return False, 0.0
    lv, _ = r
    if lv[0].shape != rgba.shape:
        return False, 0.0
    fmt = read_ktx2_levels(sidecar_bytes)[0]
    p = psnr(lv[0], rgba, 2 if fmt == 141 else 4)
    return p >= floor, p

def convert_one(job):
    """job: dict(kind, src (path | bytes), ext, dst, sidecar (bytes | None), srgb, marker_wanted). Returns a result dict or None (kept).
    With job['tex_cache'] the result is content-addressed (converter + options + source and sidecar bytes): an unchanged texture is
    copied from the cache instead of re-converted, so one changed data file no longer re-converts all ~11k textures."""
    try:
        if job.get('tex_cache'):
            return _convert_cached(job)
        return _convert(job)
    except Unsupported as e:
        return {'skip': str(e)}
    except Exception as e:   # undecodable source (truncated file): stays as it is and the gate reports it
        return {'skip': f'{type(e).__name__}: {e}'}

def job_bytes(src):
    """A job's source: file bytes, or the bytes themselves (a stock.mc2pak member is read out of its pack)."""
    return src if isinstance(src, (bytes, bytearray)) else Path(src).read_bytes()

def bc_cook_module():
    try:
        from assets import bc_cook
    except ImportError:
        import bc_cook
    return bc_cook

def ktx2_kvd(data):
    """The key/value block of a KTX2 as stored (what a recook carries over: the MC2SRC legacy-source marker)."""
    off, n = struct.unpack_from('<2I', data, 56)
    return bytes(data[off:off + n])

def kvd_marker(kvd):
    """'kind n desc' of the MC2SRC entry in a key/value block, or 'self 0 0' when it has none."""
    at = 0
    while at + 4 <= len(kvd):
        n = struct.unpack_from('<I', kvd, at)[0]
        kv = kvd[at + 4:at + 4 + n]
        if kv.startswith(b'MC2SRC\0'):
            return kv[7:].split(b'\0')[0].decode()
        at += 4 + ((n + 3) & ~3)
    return 'self 0 0'

def _convert_cached(job):
    h = hashlib.sha256(f"{job['conv_fp']}|{job['ext']}|{job.get('srgb', False)}|{job.get('legacy_alias')}|".encode())
    h.update(job_bytes(job['src']))
    if job.get('bc'):   # the BC outcome depends on the policy, the encoder binary, the file name (role) and the carried key/values
        h.update(f"|bc:{bc_cook_module().cache_id()}|{job.get('key')}|".encode() + job.get('kvd', b''))
    elif job.get('kvd'):
        h.update(b'|kvd|' + job['kvd'])
    if job.get('sidecar_path'):
        h.update(b'|sidecar|' + Path(job['sidecar_path']).read_bytes())
    entry = Path(job['tex_cache']) / h.hexdigest()[:2] / h.hexdigest()
    if job.get('bc'):
        # A recook writes tens of thousands of entries: the shared pak cache's per-write sweep and prefix locks serialize every worker.
        # Entries are published atomically and keyed by content, so concurrent workers need no lock.
        return _convert_cached_locked(job, entry, lambda size: None)
    with pak_cache_entry(entry.parent) as reserve:
        return _convert_cached_locked(job, entry, reserve)

def _convert_cached_locked(job, entry, reserve):
    res_path, ktx_path = entry.with_suffix('.json'), entry.with_suffix('.ktx2')
    if res_path.is_file() and ktx_path.is_file():
        res = json.loads(res_path.read_text(encoding='utf-8'))
        Path(job['dst']).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ktx_path, job['dst'])
        if hashlib.sha256(Path(job['dst']).read_bytes()).hexdigest() == res.get('ktx2_sha256'):
            return res
    res = _convert(job)
    entry.parent.mkdir(parents=True, exist_ok=True)
    tmp = ktx_path.with_suffix(f'.{os.getpid()}.tmp')
    reserve(Path(job['dst']).stat().st_size + len(json.dumps(res)))
    shutil.copyfile(job['dst'], tmp)
    os.replace(tmp, ktx_path)
    tmp = res_path.with_suffix(f'.{os.getpid()}.tmp')
    tmp.write_text(json.dumps(res), encoding='utf-8')
    os.replace(tmp, res_path)   # written last: a half-written entry is a miss
    return res

def _convert(job):
    res = {}
    if job['ext'] == '.ktx2':   # an already lossless sidecar: re-encoded with Zstd, levels untouched
        levels, srgb = ktx2_to_levels(job_bytes(job['src']))
        kvd = job.get('kvd', b'')   # a recook carries the member's own legacy-source marker
        marker = kvd_marker(kvd)
    else:
        rgba, marker = load_source(job['src'], job['ext'])
        if job.get('sidecar_path'):
            ok, p = sidecar_agrees(rgba, Path(job['sidecar_path']).read_bytes(), 30.0)
            res['sidecar_psnr'] = round(p, 2)
            res['sidecar_superseded'] = bool(ok)
        levels, srgb = mip_chain(rgba), job.get('srgb', False)
        kvd = kvd_for(marker) if job.get('legacy_alias') else b''
    data = None
    res['format'] = 'rgba8'
    if job.get('bc'):   # BC7 / BC5 when it matches the lossless chain, else the chain stays RGBA8 and says why
        cooked = bc_cook_module().recook(levels, job['key'], srgb, kvd)
        if 'stats' in cooked:
            res['bc'] = cooked['stats']
        if cooked['accepted']:
            data, res['format'] = cooked['ktx2'], 'bc5' if cooked['vk'] == 141 else 'bc7'
        else:
            res['bc_kept'] = cooked['reason']
    if data is None:
        data = build_ktx2(levels, srgb, kvd)
    Path(job['dst']).parent.mkdir(parents=True, exist_ok=True)
    Path(job['dst']).write_bytes(data)
    h = hashlib.sha256()
    for l in levels:
        h.update(l.tobytes())
    res.update(pixels_sha256=h.hexdigest(), ktx2_sha256=hashlib.sha256(data).hexdigest(), bytes=len(data), marker=marker)
    return res

# ---------------------------------------------------------------- packing

def sha256_file(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for c in iter(lambda: f.read(1 << 20), b''):
            h.update(c)
    return h.hexdigest()

def pack_zip(out, members, unit, manifest_json=None, carried_aliases=(), level=3):
    """members: sorted list of (key, Path | bytes, comment | None). Deterministic mc2pak: ZIP64 + Zstandard entries (method 93), first
    entry the stored mc2pak.json manifest the engine's PakZip requires. A pack of loose content has one synthetic source named for its
    unit (no FST TOC to hash-bind to), carried in every entry's comment; the stock pack passes its own manifest and per-entry sources."""
    out = Path(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    name = unit.lower().replace('/', '_')
    own_manifest = manifest_json is not None   # the stock pack mirrors the FSTs one to one: no aliases there
    if manifest_json is None:
        manifest_json = json.dumps({'format': 1, 'sources': [{'name': name, 'size': 0, 'toc_hash': '0' * 16, 'entries': len(members)}]},
                                   separators=(',', ':')).encode()
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_ZSTANDARD, compresslevel=level, allowZip64=True) as z:
        z.comment = b'MechCommander 2 asset pack (ZIP container, Zstandard entries). Packed by tools/assets/pack_assets.py.'
        mi = zipfile.ZipInfo('mc2pak.json', (1980, 1, 1, 0, 0, 0))
        mi.compress_type = zipfile.ZIP_STORED
        mi.external_attr = 0o100644 << 16
        z.writestr(mi, manifest_json)
        by_hash, aliases, stored_lower = {}, [], set()
        for key, src, comment in members:
            data = src if isinstance(src, bytes) else src() if callable(src) else Path(src).read_bytes()   # a callable defers a big read to its turn
            digest = hashlib.sha256(data).digest()
            if data and not own_manifest and digest in by_hash:   # identical bytes (the 512 / 1024 tree tiers): one stored copy, the name rides mc2pak.aliases
                if key.lower() not in stored_lower:   # a case-only twin of a stored member is the same name to the engine
                    aliases.append(f"{key.lower()}\t{by_hash[digest].lower()}\t{(comment or name.encode()).decode()}\n")
                continue
            by_hash[digest] = key
            stored_lower.add(key.lower())
            zi = zipfile.ZipInfo(key, (1980, 1, 1, 0, 0, 0))
            zi.compress_type = (zipfile.ZIP_STORED if len(data) >= MAX_PAK_MEMBER - 8 * 1024**2
                                else zipfile.ZIP_ZSTANDARD)
            zi.external_attr = 0o100644 << 16
            zi.comment = comment if comment is not None else name.encode('utf-8')
            z.writestr(zi, data, compresslevel=level)
        aliases += carried_aliases
        if aliases:
            ai = zipfile.ZipInfo('mc2pak.aliases', (1980, 1, 1, 0, 0, 0))
            ai.compress_type = zipfile.ZIP_STORED
            ai.external_attr = 0o100644 << 16
            z.writestr(ai, ''.join(aliases).encode())

SCRATCH_MARKS = ('/_aoktxtmp/', '/_tga_slim_backup/')   # cook scratch and the residency-slim backup of stock TGAs (never loaded): never shipped

PACK_IMAGES = {'.tga', '.png', '.jpg', '.jpeg', '.ktx2'}
RELEASE_PAK_LIMIT = 1900 * 1024**2
MAX_PAK_MEMBER = 1024**3  # PakZip::kMaxInRamImage

def packable(rel):
    """Only what the engine reads through File/VFS goes into a pack: textures and the tgl glb meshes under data/. Everything else
    stays loose because native-path readers (mission beauty sidecars .r32/.png, mod manifests and mod content, json/fit/csv tuning,
    string and UI catalogs) cannot see a pack member: packing them silently dropped them (A/B of 11-29, [VISUAL_*] NOT FOUND)."""
    low = rel.lower()
    if not low.startswith('data/') or low.startswith(('data/missions/', 'data/model_overrides/', 'data/tree_maker/')):
        return False
    ext = os.path.splitext(low)[1]
    return ext in PACK_IMAGES or (ext in ('.glb', '.gltf') and '/tgl/' in low) or (ext == '.ttf' and low.startswith('data/fonts/ui/'))

def pack_units(root):
    """(unit name, pack path relative to the install) -> [(rel path, key within pack)]"""
    root = Path(root)
    units = {}
    for p, rel in walk(root):
        if packable(rel):
            units.setdefault(('data', 'paks/loose.mc2pak'), []).append((rel, rel))
    return units


BACKUP_DIRS = ('_preclaude_bak', 'mc2x_dgvoodoo_backup')
BACKUP_SUFFIXES = ('.bak', '.old', '.orig', '.orig_normal', '.bak-bilinear')   # the last two: re-cook leftovers no loader names
REFERENCE_TEXT = ('.fit', '.csv', '.abl', '.cfg', '.txt', '.ini', '.json', '.fst', '.tgl', '.xml', '.lua')

def backup_rule(rel):
    """Owner 12-04: backups never ship. Returns the rule a path matches (suffix / backup-name / backup-dir) or None. A bare
    '_old' inside a name is NOT a backup (data/tgl/*_old.tgl is real content)."""
    parts = rel.replace(chr(92), '/').lower().split('/')
    if any(part in BACKUP_DIRS for part in parts[:-1]) or parts[-1] in BACKUP_DIRS:
        return 'backup-dir'
    if any(part.endswith(BACKUP_SUFFIXES) for part in parts):
        return 'suffix'
    if any('backup' in part for part in parts):
        return 'backup-name'
    return None

# Owner 12-04 ("the 100k of txm files", "water.tga files ... are for the cpu water not the new gpu water"): runtime
# caches and CPU-water-only textures never ship.
#  - data/textures/**/*.txm: content-keyed terrain tile cache (mclib/terrtxm.cpp txmCacheName); the engine rebuilds any
#    missing file on first mission load.
#  - data/textures/<colormap>.water.tga and <colormap>.waterNNNN.tga (root of data/textures only): the legacy CPU water
#    texture and spray frames. The Vulkan GPU water island never samples them: renderWaterFastPath
#    (gameos/gameos/gameos_graphics_water.cpp) discards both handles and the water shaders bind no such texture.
#    Subdirectory art such as data/textures/64/water_ocean.tga is NOT matched.
WATER_TGA = re.compile(r'^[^/]+\.water(\d{4})?\.tga$')

def runtime_cache_rule(rel):
    """Return 'txm-cache' / 'cpu-water-tga' when rel (path inside a data root) is excluded from the release, else None."""
    low = rel.replace(chr(92), '/').lower()
    if not low.startswith('data/textures/'):
        return None
    if low.endswith('.txm'):
        return 'txm-cache'
    if WATER_TGA.match(low[len('data/textures/'):]):
        return 'cpu-water-tga'
    return None

def prune_runtime_cache(root, label=''):
    """Delete the runtime_cache_rule files under root (a gamedata stage or one campaign mod tree). Returns {rule: [count, bytes]}."""
    totals = {}
    for p, rel in list(walk(Path(root))):
        rule = runtime_cache_rule(rel)
        if rule:
            size = p.stat().st_size
            p.unlink()
            entry = totals.setdefault(rule, [0, 0])
            entry[0] += 1
            entry[1] += size
    print(f"[release] {label}dropped runtime-cache files (owner 12-04): {totals}", flush=True)
    return totals

def prune_backups(root, rules=None, label='', *, keep=()):
    """Delete backup files under root, except any whose name another small text file in root references (kept and reported).
    rules, when given, accumulates deleted bytes per rule."""
    root = Path(root)
    found = [(p, rel, backup_rule(rel)) for p, rel in walk(root)]
    found = [f for f in found if f[2] and f[1].casefold() not in keep]
    if not found:
        return 0
    names = {p.name.lower() for p, _, _ in found}
    candidates = {p for p, _, _ in found}
    referenced = set()
    for p, rel in walk(root):
        if p in candidates or p.suffix.lower() not in REFERENCE_TEXT or p.stat().st_size > 8 * 1024**2:
            continue
        blob = p.read_bytes().lower()
        referenced.update(n for n in names if n.encode() in blob)
    removed = 0
    for p, rel, rule in found:
        if p.name.lower() in referenced:
            print(f"[release] KEPT backup-named file {label}{rel}: referenced by content", flush=True)
            continue
        size = p.stat().st_size
        p.unlink()
        removed += 1
        if rules is not None:
            rules[rule] = rules.get(rule, 0) + size
    for d in sorted((d for d, _, _ in os.walk(root) if Path(d) != root), key=len, reverse=True):
        if not os.listdir(d):
            os.rmdir(d)
    print(f"[release] {label}dropped {removed} backup files {rules}", flush=True)
    return removed


def prune_release_file(source, logical_path):
    from release_asset_guard import _inspect

    with source.open("rb") as payload:
        violations = _inspect(logical_path, payload, reject_archives=True)
    if not violations:
        return False
    print(f"[release] excluded {violations[0]}", flush=True)
    source.unlink()
    return True


def pack_release_data(root, pakrel, unit):
    """Pack VFS-readable release files and leave native-path files loose."""
    root = Path(root)
    files = [(source, rel) for source, rel in sorted(walk(root), key=lambda item: item[1])
             if not (rel.startswith("data/") and prune_release_file(source, f"mods/{unit}/{rel}"))
             and packable(rel)]
    units = pack_release_parts(root, pakrel, unit, files)
    packed = {key for record in units.values() for key in record["members"]}
    for source, rel in files:
        if rel in packed:
            source.unlink()
    return units


def pack_release_parts(root, pakrel, unit, files):
    limit = RELEASE_PAK_LIMIT
    units = {}
    batch = []
    size = 0

    def flush():
        path = Path(pakrel)
        if units:
            path = path.with_stem(f"{path.stem}-{len(units) + 1}")
        tiers = {}
        members = list(batch)
        for i, (rel, source, _) in enumerate(batch):
            tier = re.fullmatch(r"(data/(?:tgl|textures))/\d+(?:overlay[s]?|mask)?/([^/]+\.tga)", rel.lower())
            if tier:
                tiers.setdefault(tier.groups(), []).append((i, source))
        for copies in tiers.values():
            if len(copies) < 2:
                continue
            originals = {}
            for i, source in copies:
                key = campaign_payload_key(source.read_bytes(), ".tga")
                if key is not None:
                    original = originals.setdefault(key, source)
                    if original != source:
                        print(f"[campaign-tier] {unit} {source.stat().st_size} {members[i][0]}")
                        members[i] = (members[i][0], original, None)
        pack_zip(root / path, members, unit)
        units[path.as_posix()] = {
            "sha256": sha256_file(root / path),
            "bytes": (root / path).stat().st_size,
            "members": [key for key, _, _ in batch],
        }
        batch.clear()

    for source, rel in files:
        # Budget for incompressible members and ZIP overhead.
        cost = source.stat().st_size
        if cost > MAX_PAK_MEMBER:
            continue
        cost += cost // 100 + 1024 + 4 * len(rel.encode())
        if cost >= limit:
            continue
        if size + cost >= limit:
            flush()
            size = 0
        batch.append((rel, source, None))
        size += cost
    if batch:
        flush()
    return units


def pack_shared_release_data(root, mods):
    """Store cross-campaign twins once, mounted at each original mod's priority."""
    from release_asset_guard import release_junk

    by_name = {}
    for mod in mods:
        by_key = {}
        for source, rel in walk(mod):
            if (not rel.lower().startswith("data/missions/") and release_packable(rel)
                    and not release_junk(f"mods/{mod.name}/{rel}")):
                by_key.setdefault(release_key(rel), []).append((source, rel))
        for entries in by_key.values():
            if len(entries) == 1:
                source, rel = entries[0]
                by_name.setdefault(rel.lower(), []).append((mod, source, rel))

    groups = {}
    for name, entries in sorted(by_name.items()):
        if len(entries) < 2:
            continue
        twins = {}
        for mod, source, rel in entries:
            twins.setdefault(sha256_file(source), []).append((mod, source, rel))
        if len(twins) > 1 and Path(name).suffix in (PACK_IMAGES - {".ktx2"}) | {".pak"}:
            decoded = {}
            for digest, copies in twins.items():
                key = campaign_payload_key(copies[0][1].read_bytes(), Path(name).suffix)
                decoded.setdefault(key or digest, []).extend(copies)
            twins = decoded
        for copies in twins.values():
            if len(copies) > 1 and not any(
                    prune_release_file(source, f"mods/{mod.name}/{rel}")
                    for mod, source, rel in copies):
                owners = tuple(sorted(mod.name for mod, _, _ in copies))
                groups.setdefault(owners, []).append((name, copies))

    packs, mounts = {}, {}
    for group, (owners, entries) in enumerate(sorted(groups.items()), 1):
        unit = f"shared-{group}"
        pakrel = f"paks/{unit}.mc2pak"
        parts = pack_release_parts(root, pakrel, unit,
                                   [(copies[0][1], name) for name, copies in entries])
        if not parts:
            continue
        packs.update(parts)
        packed = {key for record in parts.values() for key in record["members"]}
        for name, copies in entries:
            if name in packed:
                for _, source, _ in copies:
                    print(f"[campaign-shared] {source.relative_to(root).as_posix()} "
                          f"{source.stat().st_size} {unit}", flush=True)
                    source.unlink()
        for owner in owners:
            mounts.setdefault(owner, []).extend(parts)
    return packs, mounts


def release_packable(rel):
    low = rel.lower()
    return packable(rel) or (low.endswith(PACKET_ARCHIVE)
                             and low.startswith(("data/sound/", "data/objects/", "data/missions/")))


def release_key(name):
    name = name.lower().replace("\\", "/")
    return name[:-5] if name.endswith((".tga.ktx2", ".png.ktx2", ".jpg.ktx2")) else name


def campaign_payload_key(raw, suffix):
    """Compare decoded image pixels or decoded PacketFile slots in index order."""
    import io
    import zlib

    try:
        if suffix == ".ktx2":
            decoded = levels_of_ktx2(raw)
            if decoded is None:
                return None
            pixels = decoded[0][0]
        elif suffix in PACK_IMAGES:
            with Image.open(io.BytesIO(raw)) as image:
                pixels = np.asarray(image.convert("RGBA"))
        elif suffix == ".pak":
            from mission_codec import packet

            magic, first = struct.unpack_from("<II", raw)
            if magic != 0xfeedface or first % 4 or not 8 <= first <= len(raw):
                return None
            slots = struct.unpack_from(f"<{first // 4 - 2}I", raw, 8)
            # Preserve empty slots and storage type 1 (in-place packets).
            return "packet-identical", tuple(
                (entry >> 29 if entry >> 29 in (1, 7) else 0,
                 hashlib.sha256(packet(raw, i)).digest())
                for i, entry in enumerate(slots))
        elif suffix in {".csv", ".fit", ".ini", ".abl", ".txt"}:
            text = raw.replace(b"\r\n", b"\n").replace(b"\r", b"\n")
            if suffix in {".fit", ".ini"}:
                # FitIniFile reads typed ids case-insensitively. Block names and values are case-sensitive.
                text = re.sub(rb"(?m)^(\w+ [A-Za-z_][A-Za-z0-9_]*)(?=[ \t]*=)",
                              lambda match: match[1].lower(), text)
            lines = text.split(b"\n")
            return "text-identical", b"\n".join(line.rstrip(b" \t") for line in lines).rstrip(b"\n")
        else:
            return None
        return "pixel-identical", pixels.shape, hashlib.sha256(pixels.tobytes()).digest()
    except (AssertionError, OSError, ValueError, RuntimeError, struct.error, zlib.error):
        return None


def campaign_object_upscale(raw, stock, suffix):
    """Only classify integer enlargements of the stock 128px object art."""
    import io

    try:
        if suffix == ".ktx2":
            decoded = levels_of_ktx2(stock)
            reference = next((level for level in decoded[0] if level.shape[:2] == (128, 128)),
                             None) if decoded else None
        else:
            with Image.open(io.BytesIO(stock)) as image:
                reference = np.asarray(image.convert("RGBA"))
        if reference is None or reference.shape[:2] != (128, 128):
            return False
        with Image.open(io.BytesIO(raw)) as image:
            w, h = image.size
            if w != h or w <= 128 or w % 128:
                return False
            reduced = np.asarray(image.convert("RGBA").resize((128, 128), Image.Resampling.BOX))
        delta = np.abs(reduced.astype(np.int16) - reference)
        return np.array_equal(reduced[:, :, 3], reference[:, :, 3]) and (
            delta[:, :, :3].mean() <= 3 and np.quantile(delta[:, :, :3], .99) <= 16)
    except (AssertionError, OSError, ValueError, RuntimeError, struct.error):
        return False


def campaign_match(raw, suffix, other, other_suffix):
    if raw == other:
        return "byte-identical"
    if suffix == ".ktx2" and other_suffix == ".ktx2":
        # rel01 review (GLM B5, Astra 8): two KTX2s are the same texture only when every level, the sRGB format and the
        # DFD/KVD agree; mip 0 alone misses authored distance mips and colour space.
        identity = ktx2_identity(raw)
        return "ktx2-identical" if identity is not None and identity == ktx2_identity(other) else None
    decoded = campaign_payload_key(raw, suffix)
    return decoded[0] if decoded is not None and decoded == campaign_payload_key(other, other_suffix) else None


# Exodus and Magic also contain this earlier generated mc2_01 upscale.
APRIL_MC2_01_TGA = "3d1744c705226a566df68f98494e2b8463ca0f4a8803702e3cc7a13b30f56764"

# Owner 12-04: a campaign keeps no colormap copy the game never reads or that stock already serves.
# The game reads one file per map (mclib/terrtxm2_load.cpp TerrainColorMap::init, terrtxm2_internal.h tryLoadBurninJpg):
# <map>.burnin.jpg first; PNG bytes (a packed .jpg.ktx2 alias) yield to <map>.burnin.tga when one exists, and an
# undecodable or non-square JPEG falls back; then <map>.burnin.tga; then <map>.tga (shadows burned in at load).
COLORMAP = re.compile(r"data/textures/([^/.]+)\.(burnin\.jpg|burnin\.tga|tga)")
COLORMAP_FORMS = ("burnin.jpg", "burnin.tga", "tga")
# Owner 12-04: a campaign keeps only what the game reads. The terrain beautify bake writes these authoring previews beside
# its sidecars; no engine loader reads them (scripts/check-deploy-hygiene.py DIAGNOSTIC_PATTERNS).
BAKE_DIAGNOSTIC = re.compile(r"data/missions/[^/]+\.beauty/[^/]*(?:[_.]preview\.png|_heatmap\.png|_report\.json)")
# Terrain material normals (terrtxm2_load.cpp materialArrays) resolve through the VFS like any texture.
TERRAIN_NORMAL = re.compile(r"data/textures/(?:mat\d|detail)_normal\.tga")
# Owner 12-04: the Exodus and Magic Expansion sources carry HD copies (our upscales) of art the base already serves; the
# release keeps the base copy. rel01 review (GLM B1, Astra 5): only where a lower layer serves the same picture at that
# key; art nothing below provides (rommel, jevelin, campaign skies, the MCO mech icon sheet, map water textures) stays.
BASE_HD_TEXTURE_MODS = ("exodus-fdb13205", "magic-expansion-ea22d07b")
BASE_HD_TEXTURE_DIRS = ("data/textures/", "data/tgl/", "data/art/")
# Mean per-pixel difference (max over RGB, 0-255) of two pictures composited over grey, reduced to the smaller size and
# blurred 3x3, at or below which they are the same art. Measured on the Exodus sources (E:/mc2-live/proofs/campaign-dedup-6/
# hdmetric-exodus.png): upscales and re-encodes of the base art score <= 12, different art (skies, fx, cement) >= 19.
SAME_PICTURE_LIMIT = 12.0
# Generated by our terrain pipeline (the .normalmap reader dates from 2026-04, after both mods), byte-identical in both.
OUR_GENERATED_TGAS = {"e069e3cdd6a042901464b9ad0b561d764237b7fda1746a53a87c4065fdc84ab3": "mc2_01.normalmap.tga"}


def base_hd_texture_candidate(mod_id, rel):
    """A staged Exodus/Magic texture the base may already serve (burn-ins follow the colormap rules)."""
    low = rel.replace("\\", "/").lower()
    return (mod_id in BASE_HD_TEXTURE_MODS and low.endswith(".tga") and low.startswith(BASE_HD_TEXTURE_DIRS)
            and not low.endswith(".burnin.tga"))


def same_picture(a, b, limit=SAME_PICTURE_LIMIT):
    """Same art at any integer scale: arrays (H, W, 4) uint8. A rescale or re-encode passes; other art does not."""
    if a.shape == b.shape and np.array_equal(a, b):
        return True
    small, big = sorted((a, b), key=lambda x: x.shape[0])
    sh, sw, bh, bw = small.shape[0], small.shape[1], big.shape[0], big.shape[1]
    if not sh or not sw or bh % sh or bw % sw or bh // sh != bw // sw:
        return False

    def flat(x):
        image = Image.alpha_composite(Image.new("RGBA", (x.shape[1], x.shape[0]), (128, 128, 128, 255)),
                                      Image.fromarray(np.ascontiguousarray(x), "RGBA")).convert("RGB")
        from PIL import ImageFilter
        return np.asarray(image.resize((sw, sh), Image.Resampling.BOX).filter(ImageFilter.BoxBlur(1)), np.int16)

    return float(np.abs(flat(a) - flat(b)).max(axis=2).mean()) <= limit


class ColormapSource:
    """One VFS candidate: the layer that serves it, its logical path, and whether its bytes are a packed KTX2."""

    def __init__(self, layer, rel, read, ktx2=False):
        self.layer, self.rel, self.read, self.ktx2 = layer, rel, read, ktx2
        self._raw = None

    def raw(self):
        if self._raw is None:
            self._raw = self.read()
        return self._raw

    def png(self):
        return (self.ktx2 and self.rel.endswith(".jpg")) or self.raw()[:8] == PNG_MAGIC

    def pixels(self):
        import io

        if self.ktx2:
            return levels_of_ktx2(self.raw())[0][0]
        with Image.open(io.BytesIO(self.raw())) as image:
            return np.asarray(image.convert("RGBA"))


def square_image(source):
    """tryLoadBurninJpg accepts only a square image its stb decoder reads; anything else falls back to the TGA."""
    import io

    if source.ktx2:
        shape = source.pixels().shape
        return shape[0] == shape[1]
    try:
        with Image.open(io.BytesIO(source.raw())) as image:
            image.load()  # Astra 11: a truncated file that only parses its header still falls back to the TGA
            return image.format in ("JPEG", "PNG") and image.size[0] == image.size[1]
    except (OSError, ValueError, SyntaxError):
        return False


def usable_burnin_jpeg(raw):
    """rel01 review (Astra 11): a raw JPEG the loader keeps (terrtxm2_internal.h tryLoadBurninJpg: it decodes the whole
    image and needs it square); a truncated or broken one falls back to the TGA, so that TGA must stay."""
    import io

    if raw[:3] != b"\xff\xd8\xff":
        return False
    try:
        with Image.open(io.BytesIO(raw)) as image:
            image.load()
            return image.format == "JPEG" and image.size[0] == image.size[1]
    except (OSError, ValueError, SyntaxError):
        return False


def colormap_winner(lookup, name):
    """The ColormapSource the game decodes for map `name`; lookup(rel) returns the VFS winner of rel or None."""
    jpg = lookup(f"data/textures/{name}.burnin.jpg")
    tga = lookup(f"data/textures/{name}.burnin.tga")
    # A packed JPG served as PNG yields to the lossless burn-in TGA when one exists.
    if jpg is not None and not (tga is not None and jpg.png()) and square_image(jpg):
        return jpg
    return tga or lookup(f"data/textures/{name}.tga")


def same_colormap(a, b):
    """Same decoded pixels and the same burn state (a plain <map>.tga gets shadows burned in at load)."""
    if (a.rel.endswith(".burnin.jpg") or a.rel.endswith(".burnin.tga")) != (
            b.rel.endswith(".burnin.jpg") or b.rel.endswith(".burnin.tga")):
        return False
    if a.raw() == b.raw() and a.ktx2 == b.ktx2:
        return True
    if a.ktx2 and b.ktx2:
        identity = ktx2_identity(a.raw())
        return identity is not None and identity == ktx2_identity(b.raw())
    try:
        left, right = a.pixels(), b.pixels()
    except (AssertionError, OSError, ValueError, RuntimeError, struct.error, TypeError):
        return False
    return left.shape == right.shape and np.array_equal(left, right)


# Owner 12-04 (B2): the REAP campaigns share content no other MC2X campaign has. Their family layer mounts between each
# REAP campaign and mc2x-compat; it is a hidden dependency, never a player pick (campaign_mod_catalogue.h skips hidden).
FAMILY_LAYERS = {
    "reap-compat": (re.compile(r"reap(?:2|3|-pmc-projects)-[0-9a-f]{8}"), "mc2x-compat", "REAP Family Base"),
}


def casefold_index(pairs, label, key=None):
    """{folded rel: path} for (path, rel) pairs. rel01 review (Astra 10): names that differ only in case must hold the
    same bytes; otherwise which one a case-insensitive install keeps is an accident, so the cut stops."""
    key = key or release_key
    index = {}
    for path, rel in pairs:
        folded = key(rel)
        if folded in index and sha256_file(index[folded]) != sha256_file(path):
            raise ValueError(f"{label}: {index[folded]} and {path} differ only in case but hold different bytes")
        index.setdefault(folded, path)
    return index


def add_family_layers(mods_root, manifests):
    """Create each family layer that has 2+ member campaigns and mount it directly above the members' compat base."""
    for family, (members, base, name) in FAMILY_LAYERS.items():
        owners = [mod for mod, manifest in manifests.items()
                  if members.fullmatch(mod.name) and base in manifest.get("dependencies", [])]
        if len(owners) < 2:
            continue
        layer = Path(mods_root) / family
        (layer / "data").mkdir(parents=True, exist_ok=True)
        manifests.setdefault(layer, {"id": family, "name": name, "type": "dependency", "version": "1.0",
                                     "description": "Content shared by the " + name.removesuffix(" Base") + " campaigns.",
                                     "hidden": True, "bundled": True, "dependencies": [base]})
        for mod in owners:
            dependencies = manifests[mod]["dependencies"]
            if family not in dependencies:
                dependencies.insert(dependencies.index(base), family)
        print(f"[campaign-family-layer] {family} over {base}: {', '.join(sorted(m.name for m in owners))}", flush=True)


def prune_campaign_copies(root, manifests, *, burnin_overlay=None, movie_overlay=None, campaign_fits=None):
    """Reduce staged copies in campaign, family and shared compatibility order.
    campaign_fits maps each released campaign FIT path to its bytes: the missions a campaign actually plays."""
    from tools.mc2x_import.fst import decompress_entry, fst_entries

    # Narrow families first: a REAP twin lands in reap-compat before the MC2X-wide pass looks at it.
    families = (*FAMILY_LAYERS, "mc2x-compat", "mco-compat")
    mods = {mod.name: mod for mod in manifests}
    deps = {mod.name: list(manifest.get("dependencies", [])) for mod, manifest in manifests.items()}
    for mod, dependencies in deps.items():
        family = next((dep for dep in dependencies if dep in families), None)
        print(f"[campaign-family] {mod} {family or ('compat' if mod in (*families, 'compat-core') else 'stock')}")

    base_disk = {release_key(rel): path for path, rel in walk(root / "data")}
    generated = {"data/textures/" + path.name.lower(): path
                 for path in burnin_overlay.glob("*.burnin.*")
                 if path.is_file()} if burnin_overlay is not None else {}
    # The movie ZIP installs these loose, outside gamedata staging.
    overlays = casefold_index(((path, "data/movies/" + path.name)
                               for path in movie_overlay.glob("*.bik", case_sensitive=False) if path.is_file()),
                              "movie overlay") if movie_overlay is not None else {}
    # A second prune of the same stage finds the movie copies already gone, so the mods that now rely on the movie ZIP
    # are kept beside the mod dirs (the campaign zips list their members explicitly and never carry this file).
    record = Path(next(iter(manifests))).parent / ".release-prune.json" if manifests else None
    movie_pack_users = set(json.loads(record.read_text(encoding="utf-8"))["movie_pack_users"]
                           if record is not None and record.is_file() else ())
    changes = [0]
    fst = {}
    config = root / "system.cfg"
    archives = re.findall(r'(?im)^\s*st\s+File\d+\s*=\s*"([^"\r\n]+\.fst)"',
                          config.read_text(encoding="latin1")) if config.is_file() else []
    for archive in archives:
        if (root / archive).is_file():
            for off, comp, real, name, lz, data in fst_entries(root / archive):
                fst.setdefault(release_key(name), (off, comp, real, lz, data))

    files = {mod.name: casefold_index(((path, rel) for path, rel in walk(mod) if rel.lower().startswith("data/")),
                                      mod.name, str.lower)
             for mod in manifests}
    # Release manifests use the family -> core hierarchy. The core mounts
    # below the family, including when a campaign already names it.
    core = "compat-core"
    loadouts = {}
    for mod, direct in deps.items():
        parents = list(direct)
        for family in families:
            if family in parents and core in deps.get(family, []):
                if core in parents and parents.index(core) < parents.index(family):
                    parents.remove(core)
                if core not in parents:
                    parents.insert(parents.index(family) + 1, core)
        loadouts[mod] = [mod, *parents]

    def eligible(rel):
        # Campaign discovery and terrain sidecars also use native directory scans.
        return not rel.startswith(("data/campaign/", "data/campaigns/", "data/missions/", "data/model_overrides/",
                                   "data/defs/equipment/")) and ".beauty/" not in rel

    def drop(mod, rel, rule):
        path = files[mod].pop(rel)
        print(f"[campaign-prune] {mod} {path.stat().st_size} {rule} {rel}")
        path.unlink()
        changes[0] += 1

    # Owner 12-04: a campaign is its released missions. Maps no released campaign FIT plays (for example the MC2X
    # demo missions every MC2X install carries) start only from Solo Missions or the editor, so twins of their mission
    # payloads and colormaps may move into the family layer even for consumers that never had them (the FITs stay).
    referenced = {}
    for fit, raw in (campaign_fits or {}).items():
        names = re.findall(rb'(?im)^\s*st\s+FileName\s*=\s*"([^"\r\n]+)"', raw)
        referenced.setdefault(Path(fit).parents[2].name, set()).update(n.decode("latin1").lower() for n in names)

    def map_of(rel):
        for folder in ("data/missions/", "data/textures/"):
            if rel.startswith(folder):
                parts = rel[len(folder):].split("/")
                if len(parts) == 1 or (folder == "data/missions/" and len(parts) == 2 and parts[0].endswith(".beauty")):
                    return parts[0].split(".")[0]
        return None

    def plays(mod, stem):
        return any(stem == name or stem.startswith(name + "_") for name in referenced.get(mod, ()))

    campaign_layers = {mod.name for mod, manifest in manifests.items() if manifest.get("type") == "campaign"}

    def solo_fit(rel):
        return rel.startswith("data/missions/") and rel.endswith(".fit") and "/" not in rel[len("data/missions/"):]

    digest_cache = {}

    def file_digest(path):
        if path not in digest_cache:
            digest_cache[path] = sha256_file(path)
        return digest_cache[path]

    def unit_digest(mod, rel):
        """A .beauty sidecar dir is one unit: terrain_init.cpp finds visual_height_mips/visual_damp/gameplay_height.sig
        beside the resolved visual_height_4x.r32 (replace_filename), so its files only move together."""
        if ".beauty/" not in rel:
            return file_digest(files[mod][rel])
        folder = rel.rsplit("/", 1)[0] + "/"
        return hashlib.sha256("".join(f"{key}\t{file_digest(files[mod][key])}\n" for key in sorted(files[mod])
                                      if key.startswith(folder)).encode()).hexdigest()

    def mission_payload(rel):
        """The heavy per-map mission files: the terrain .pak (mission_init.cpp opens it through File, i.e. the VFS) and
        the .beauty sidecars (terrain_init.cpp resolves them with LookupModAbsolutePath, the merged mod index of the
        campaign and its dependencies). The mission .fit/.abl stay with the campaign: the solo-mission list scans
        <mod>/data/missions/*.fit natively (GuiRuntime/PlayerSettings.h scanModCampaigns)."""
        if not rel.startswith("data/missions/"):
            return False
        name = rel[len("data/missions/"):]
        return ("/" not in name and name.endswith(".pak")) or (name.count("/") == 1 and name.split("/")[0].endswith(".beauty"))

    def has_map(mod, stem):
        """The consumer carries a file of that map (a mission file or a colormap): a hoisted twin could change what it
        reads (dedup-5 resolution failure: a hoisted corona.burnin.jpg outranked carver-v-mc2x's own corona.burnin.tga)."""
        return any(map_of(key) == stem for key in files.get(mod, {}))

    def share(group, parent):
        if len(group) < 2:
            return
        consumers = [layers for mod, layers in loadouts.items() if mod != parent and parent in layers]
        paths = {}
        for mod in group:
            for rel in files[mod]:
                paths.setdefault(rel, []).append(mod)
        for rel, owners in sorted(paths.items()):
            stem = map_of(rel) if campaign_fits else None
            unplayed = stem is not None and not any(plays(mod, stem) for mod in owners)
            # Owner 12-04 (dedup-6): played missions hoist too. Their payload resolves through the VFS (mission_payload),
            # and a consumer that holds no file of that map never opens it.
            payload = stem is not None and mission_payload(rel)
            # Owner 12-04 (B2): colormaps of maps several campaigns share (the REAP family) hoist too. The loader reads
            # data/textures colormaps through the VFS, and a consumer that never plays the map never asks for them.
            hoistable = unplayed or payload or (stem is not None and rel.startswith("data/textures/"))
            if len(owners) < 2 or rel in files[parent] or rel in overlays or (".burnin." in rel and not hoistable):
                continue
            # The Solo Missions list (GuiRuntime/PlayerFrontEnd.cpp:294 -> PlayerSettings.h:266 scanModCampaigns) reads each
            # campaign's own data/missions/*.fit from disk and skips dependency layers, so a campaign keeps every mission
            # FIT it ships, played or not; only compat layers pass FIT twins on to their parent.
            if solo_fit(rel) and any(mod in campaign_layers for mod in owners):
                continue
            support_pak = (rel.startswith("data/missions/") and rel.endswith(".pak")
                           and rel[:-4] + ".fit" not in mission_fits and ".beauty/" not in rel)
            # Loose mech shapes and their skins participate in stock's compatibility allowlist.
            if ((not eligible(rel) and not support_pak and not unplayed and not payload) or rel.startswith("data/tgl/")
                    or rel.endswith(".ktx2") or any(rel + ".ktx2" in layer for layer in files.values())):
                continue
            twins = {}
            digests = {}
            for mod in owners:
                digest = unit_digest(mod, rel)
                digests[mod] = digest
                twins.setdefault(digest, []).append(mod)
            for digest, copies in sorted(twins.items(), key=lambda item: -len(item[1])):
                if len(copies) < 2:
                    break
                # Compare the winning payload in every affected loadout.
                # Keep absent paths absent and keep any different override.
                for layers in consumers:
                    before = next((mod for mod in layers if rel in files.get(mod, {})), None)
                    after = next(mod for mod in layers if mod == parent
                                 or (mod not in copies and rel in files.get(mod, {})))
                    if before == after:
                        continue
                    if (before is None and after == parent and hoistable and not plays(layers[0], stem)
                            and not has_map(layers[0], stem) and lookup(layers[1:], rel) is None):
                        continue
                    if (before is None or after != parent
                            or (digests[before] if before in digests else unit_digest(before, rel)) != digest):
                        break
                else:
                    # The layers under the parent may already serve these bytes (an earlier core share took the
                    # parent's own copy): then the twins just go, instead of a second copy in the parent.
                    below = lookup(loadouts[parent][1:], rel) if ".beauty/" not in rel else None
                    if below is not None and not below.ktx2 and hashlib.sha256(below.raw()).hexdigest() == digest:
                        for mod in copies:
                            drop(mod, rel, "served-by-" + below.layer)
                        break
                    source = files[copies[0]][rel]
                    dest = mods[parent] / source.relative_to(mods[copies[0]])
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(source, dest)
                    files[parent][rel] = dest
                    digest_cache[dest] = digest_cache.get(source) or file_digest(source)
                    print(f"[campaign-promote] {parent} {source.stat().st_size} {rel}")
                    for mod in copies:
                        drop(mod, rel, "moved-to-" + parent)
                    break

    with ExitStack() as stack:
        units = sorted(p.relative_to(root).as_posix() for p in (root / "paks").glob("*.mc2pak")
                       if p.stem == "stock" or p.stem == "loose" or p.stem.startswith("loose-"))
        base_packs = release_base_index(root, units, stack)
        mission_fits = {rel for layer in (base_packs, fst, *files.values())
                        for rel in layer if rel.startswith("data/missions/") and rel.endswith(".fit")}
        mission_fits.update("data/" + rel for rel in base_disk
                            if rel.startswith("missions/") and rel.endswith(".fit"))

        def lookup(layers, rel, excluded=()):
            """The VFS winner of rel in a loadout: mod layers in priority order, then base loose, packs, FST."""
            for mod in layers:
                for key, ktx2 in ((rel, False), (rel + ".ktx2", True)):
                    path = files.get(mod, {}).get(key)
                    if path is not None and (mod, key) not in excluded:
                        return ColormapSource(mod, key.removesuffix(".ktx2"), path.read_bytes, ktx2)
            path = base_disk.get(rel.removeprefix("data/"))
            if path is not None:
                return ColormapSource("base", rel, path.read_bytes)
            if rel in base_packs:
                z, entry = base_packs[rel][0]
                return ColormapSource("base", rel, lambda: z.read(entry), entry.filename.lower().endswith(".ktx2"))
            if rel in fst:
                return ColormapSource("base", rel, lambda: decompress_entry(*fst[rel]))
            return None

        def key_of(source):
            return source.rel + (".ktx2" if source.ktx2 else "")

        def prune_colormaps():
            """Owner 12-04: drop map colormaps the game never reads, then any read copy that a lower layer already serves
            with the same pixels (and burn state). Every loadout that mounts the layer must decode the same pixels after."""
            # A plain data/textures/<name>.tga is a colormap only for a map: one with a mission FIT or a burn-in somewhere.
            # Material, detail and UI textures stay with the generic content rules.
            known = {rel[len("data/missions/"):-len(".fit")] for rel in mission_fits}
            for rel in (*base_packs, *fst, *("data/" + key for key in base_disk),
                        *(key for layer in files.values() for key in layer)):
                found = COLORMAP.fullmatch(rel.removesuffix(".ktx2"))
                if found and found[2] != "tga":
                    known.add(found[1])
            maps = {}
            for mod, layer in files.items():
                for rel in layer:
                    found = COLORMAP.fullmatch(rel.removesuffix(".ktx2"))
                    if found and found[1] in known:
                        maps.setdefault(found[1], set()).add(mod)
            for name, holders in sorted(maps.items()):
                for mod in sorted(holders):
                    mounts = [layers for layers in loadouts.values() if mod in layers]
                    read = {key_of(w) for w in (colormap_winner(lambda rel, L=layers: lookup(L, rel), name)
                                                for layers in mounts) if w is not None and w.layer == mod}
                    for form in COLORMAP_FORMS:
                        for key in (f"data/textures/{name}.{form}", f"data/textures/{name}.{form}.ktx2"):
                            if key in files[mod] and key not in read:
                                drop(mod, key, "colormap-never-read")
                    for key in sorted(read):
                        gone = {(mod, key)}
                        keep, lower = False, None
                        for layers in mounts:
                            before = colormap_winner(lambda rel, L=layers: lookup(L, rel), name)
                            if before is None or before.layer != mod or key_of(before) != key:
                                continue
                            after = colormap_winner(lambda rel, L=layers: lookup(L, rel, gone), name)
                            if after is None or not same_colormap(before, after):
                                keep = True
                                break
                            lower = after.layer
                        if not keep and lower is not None:
                            drop(mod, key, f"colormap-same-as-{lower}")

        def prune_terrain_normals():
            """Terrain material normals with the same pixels as the copy a lower layer serves at that path."""
            for mod in sorted(files):
                for rel in sorted(rel for rel in files[mod] if TERRAIN_NORMAL.fullmatch(rel)):
                    mounts = [layers for layers in loadouts.values() if mod in layers]
                    same = None
                    for layers in mounts:
                        before = lookup(layers, rel)
                        if before.layer != mod:
                            continue
                        after = lookup(layers, rel, {(mod, rel)})
                        same = after is not None and same_colormap(before, after) and after.layer
                        if not same:
                            break
                    if same:
                        drop(mod, rel, f"normal-same-as-{same}")

        def prune_base_hd():
            """Exodus/Magic HD copies: drop one only where, in every loadout it wins, the layers below serve the same
            picture at that key (see same_picture); our own generated files go regardless."""
            for mod in sorted(files):
                for rel in sorted(rel for rel in files[mod] if base_hd_texture_candidate(mod, rel)):
                    if COLORMAP.fullmatch(rel) or TERRAIN_NORMAL.fullmatch(rel):
                        continue  # the colormap and terrain-normal rules above own these keys
                    if file_digest(files[mod][rel]) in OUR_GENERATED_TGAS:
                        drop(mod, rel, "our-generated")
                        continue
                    lower = None
                    for layers in (layers for layers in loadouts.values() if mod in layers):
                        before = lookup(layers, rel)
                        if before is None or before.layer != mod:
                            continue
                        after = lookup(layers, rel, {(mod, rel)})
                        try:
                            same = after is not None and same_picture(before.pixels(), after.pixels())
                        except (AssertionError, OSError, ValueError, RuntimeError, struct.error, TypeError):
                            same = False
                        if not same:
                            lower = None
                            break
                        lower = after.layer
                    if lower is not None:
                        drop(mod, rel, f"hd-same-picture-as-{lower}")

        def prune(mod, parents, *, compare_base=False):
            for rel, path in list(files[mod].items()):
                key = release_key(rel)
                suffix = path.suffix.lower()
                parent = next((files[dep][rel] for dep in parents if dep in files and rel in files[dep]), None)
                cooked_parent = any(rel + ".ktx2" in files[dep] for dep in parents if dep in files)
                upscale = not parent and suffix == ".tga" and re.fullmatch(r"data/tgl/\d+/[^/]+\.tga", rel)
                base_file = base_disk.get(key.removeprefix("data/"))
                overlay = overlays.get(rel)
                rule = "unique"
                burnin = re.fullmatch(r"data/textures/[^/]+\.burnin\.(?:tga|ktx2)", rel)
                if burnin:
                    jpg = rel.rsplit(".", 1)[0] + ".jpg"
                    stock_jpg = base_disk.get(jpg.removeprefix("data/"))
                    if stock_jpg and stock_jpg.suffix.lower() == ".jpg" and not any(
                            jpg in files[layer] or jpg + ".ktx2" in files[layer]
                            for layer in (mod, *parents) if layer in files):
                        # A loose raw JPEG wins the same VFS key as a packed JPG
                        # alias and bypasses the loader's packed-PNG TGA fallback.
                        if usable_burnin_jpeg(stock_jpg.read_bytes()):
                            reference = generated.get(rel)
                            digest = sha256_file(path)
                            if ((reference and digest == sha256_file(reference)) or
                                    (rel == "data/textures/mc2_01.burnin.tga" and digest == APRIL_MC2_01_TGA)):
                                rule = "generated-burnin-use-stock-jpg"
                elif re.fullmatch(r"data/tgl/[^/]+\.tga", rel):
                    rule = "unused-tgl-root"
                elif BAKE_DIAGNOSTIC.fullmatch(rel):
                    rule = "bake-diagnostic"
                elif suffix == ".r32" and not re.fullmatch(
                        r"data/missions/[^/]+\.beauty/(visual_height_4x|visual_height_mips|visual_damp|height_delta)\.r32",
                        rel) and not rel.endswith(".elev.r32"):
                    rule = "unused-heightmap"
                elif eligible(rel):
                    candidates = []
                    if parent:
                        candidates = [(parent.suffix.lower(), parent.read_bytes)]
                    elif overlay and not cooked_parent:
                        candidates = [(overlay.suffix.lower(), overlay.read_bytes)]
                    elif not cooked_parent and (compare_base or upscale):
                        if base_file:
                            candidates.append((base_file.suffix.lower(), base_file.read_bytes))
                        candidates.extend((Path(entry.filename).suffix.lower(), lambda z=z, entry=entry: z.read(entry))
                                          for z, entry in base_packs.get(key, []) if suffix != ".ktx2"
                                          or Path(entry.filename).suffix.lower() == ".ktx2")
                        if key in fst:
                            candidates.append((Path(key).suffix, lambda: decompress_entry(*fst[key])))
                    # Stock compatibility discovery enumerates loose shape files.
                    if parent is None and mod in (*families, "compat-core") and suffix == ".tgl":
                        candidates = []
                    if candidates:
                        rule = "same-path-different"
                        raw = path.read_bytes()
                        matches = []
                        for ext, read in candidates:
                            other = read()
                            match = campaign_match(raw, suffix, other, ext)
                            if match and (suffix != ".ktx2" or ext == suffix):
                                matches.append(match)
                            elif upscale and campaign_object_upscale(raw, other, ext):
                                matches.append("stock-upscale")
                            else:
                                break
                        else:
                            rule = next((match for match in matches if match != "byte-identical"), matches[0])
                print(f"[campaign-inventory] {mod} {path.stat().st_size} {rule} {rel}")
                if rule not in {"unique", "same-path-different"}:
                    if overlay and not parent and not cooked_parent:
                        movie_pack_users.add(mod)  # now served by mc2-movies.zip only
                    drop(mod, rel, rule)

        # Repeat until a round changes nothing, so pruning the result again is a no-op: a core share can empty a family
        # path that a later round fills from its campaigns, or leave a campaign copy that a lower layer now serves.
        # Every round that changes anything removes files, so this ends.
        while True:
            start = changes[0]
            prune_colormaps()
            prune_terrain_normals()
            prune_base_hd()
            for mod in sorted(mods.keys() - {*families, "compat-core"}):
                # Owner 12-04: a campaign also drops what base serves where no compat layer overrides the path.
                prune(mod, loadouts[mod][1:], compare_base=True)
            for family in families:
                if family in mods:
                    prune(family, loadouts[family][1:], compare_base=True)
            if core in mods:
                prune(core, [], compare_base=True)
            for family in families:
                if family in mods:
                    # A narrower family layer (reap-compat over mc2x-compat) is one more member of its base family.
                    share(sorted(mod for mod in mods.keys() - {family, core} if family in deps[mod]), family)
            if core in mods:
                share([family for family in families if core in deps.get(family, [])], core)
            if changes[0] == start:
                break
        # No consumer may read a .beauty dir split across two layers (see unit_digest).
        for camp, layers in loadouts.items():
            winner, owner = set(), {}
            for mod in layers:
                for key in files.get(mod, {}):
                    if ".beauty/" in key and key.startswith("data/missions/") and key not in winner:
                        winner.add(key)
                        folder = key.rsplit("/", 1)[0]
                        if owner.setdefault(folder, mod) != mod:
                            raise ValueError(f"{camp}: {folder} split across {owner[folder]} and {mod}")
    if record is not None:
        record.write_text(json.dumps({"movie_pack_users": sorted(movie_pack_users & set(mods))}), encoding="utf-8")
    # rel01 review (Astra 10): mods whose movie copy now comes only from the movie ZIP (their own or a dependency's)
    # declare that ZIP as a requirement (.release-campaigns.json "movie_pack"; the install check enforces it).
    return {"movie_pack": sorted(mod for mod, layers in loadouts.items() if movie_pack_users & set(layers))}


def release_pack_index(archive):
    from release_asset_guard import pack_members

    return {release_key(name): entry for name, entry in pack_members(archive)
            if not name.startswith("mc2pak.")}


def release_pack_digest(archive, entry):
    with archive.open(entry) as payload:
        return hashlib.file_digest(payload, "sha256").hexdigest()


def pack_release_sound(root, mods):
    """Make one sound pack with logical names at their original VFS layers; returns {rel: record}, also when a base pack
    manifest exists (the record is then a base unit the campaign zips declare but do not carry)."""
    from release_asset_guard import pack_members

    def is_sound(name):
        return release_key(name).startswith("data/sound/")

    path = root / "paks/pack-manifest.json"
    manifest = json.loads(path.read_text(encoding="utf-8")) if path.exists() else None
    members, loose, staged = {}, [], []
    with tempfile.TemporaryDirectory(dir=root) as scratch:
        if manifest:
            for rel, record in manifest["units"].items():
                source = root / rel
                layer = "stock" if rel == "paks/stock.mc2pak" else "loose"
                replacement = Path(scratch) / source.name
                with zipfile.ZipFile(source) as archive:
                    entries = list(pack_members(archive))
                    if not any(is_sound(name) and entry.file_size <= MAX_PAK_MEMBER for name, entry in entries):
                        continue
                    retained, extracted = {}, {}
                    for name, entry in entries:
                        if is_sound(name) and entry.file_size <= MAX_PAK_MEMBER:
                            if entry.filename not in extracted:
                                payload = Path(scratch) / f"{source.stem}-{len(extracted)}.sound"
                                with archive.open(entry) as stream, payload.open("wb") as target:
                                    shutil.copyfileobj(stream, target)
                                extracted[entry.filename] = payload
                            owner = f"stock/{entry.comment.decode()}" if layer == "stock" else layer
                            members[f"{owner}/{release_key(name)}"] = extracted[entry.filename]
                        elif name != "mc2pak.aliases":
                            retained.setdefault(entry.filename, []).append((name, entry))
                    aliases = []
                    with zipfile.ZipFile(replacement, "w", zipfile.ZIP_ZSTANDARD, compresslevel=3) as pack:
                        for names in retained.values():
                            name, entry = names[0]
                            info = zipfile.ZipInfo(name, entry.date_time)
                            info.compress_type = entry.compress_type
                            info.comment = entry.comment
                            info.file_size = entry.file_size
                            with archive.open(entry) as stream, pack.open(info, "w") as target:
                                shutil.copyfileobj(stream, target)
                            aliases.extend(f"{alias}\t{name.lower()}\t{entry.comment.decode()}\n"
                                           for alias, _ in names[1:])
                        if aliases:
                            pack.writestr("mc2pak.aliases", "".join(aliases), zipfile.ZIP_STORED)
                # The original keeps its sound payloads until the shared pack is written and inside the budget.
                staged.append((replacement, source, record,
                               [name for names in retained.values() for name, _ in names if name != "mc2pak.json"]))

        for layer, directory in [("loose", root), *((f"mods/{mod.name.lower()}", mod) for mod in mods)]:
            disk_names = set()
            for source, rel in sorted(walk(directory), key=lambda item: item[1]):
                if (not is_sound(rel) or prune_release_file(source, f"{layer}/{rel}")
                        or source.stat().st_size > MAX_PAK_MEMBER):
                    continue
                name = f"{layer}/{release_key(rel)}"
                if name in disk_names and sha256_file(source) != sha256_file(members[name]):
                    raise ValueError(f"Conflicting case variants for {name}")
                disk_names.add(name)
                members[name] = source
                loose.append(source)
        if not members:
            return {}
        rel = "paks/sound.mc2pak"
        out = root / rel
        unique = {sha256_file(source): source.stat().st_size for source in set(members.values())}
        pack_zip(out, [(name, source, None) for name, source in sorted(members.items())], "sound")
        if out.stat().st_size >= RELEASE_PAK_LIMIT:
            out.unlink()
            raise ValueError(f"Shared sound pack exceeds release budget: {out}")
        for replacement, source, unit_record, unit_members in staged:
            replacement.replace(source)
            unit_record.update(sha256=sha256_file(source), bytes=source.stat().st_size, members=unit_members)
        for source in loose:
            source.unlink()
        record = {"sha256": sha256_file(out), "bytes": out.stat().st_size, "members": list(members)}
        if manifest:
            manifest["units"][rel] = record
            manifest["loose"] = [name for name in manifest["loose"] if (root / name).is_file()]
            path.write_text(json.dumps(manifest), encoding="utf-8")
        print(f"[release-sound] {len(members)} names, {len(unique)} unique payloads, "
              f"{sum(unique.values())} unique bytes, {out.stat().st_size} packed bytes", flush=True)
        # Always report the pack, also when the base manifest now owns it (the paks zips ship it then): every campaign
        # whose sound names it holds must declare it in .release-packs, or vfs_index.cpp skips those entries.
        return {rel: record}


def ktx2_identity(data):
    """What the engine decodes from a KTX2: header without the supercompression scheme, DFD, KVD and every decompressed level."""
    if data[:12] != KTX2_MAGIC:
        return None
    try:
        _, _, _, _, depth, layers, faces, _, scheme = struct.unpack_from("<9I", data, 12)
        if depth or layers > 1 or faces != 1 or scheme not in (0, 2):
            return None
        dfd, dfds, kvd, kvds = struct.unpack_from("<4I", data, 48)
        levels = read_ktx2_levels(data)[4]
    except Exception:
        return None
    return (data[12:44], data[dfd:dfd + dfds], data[kvd:kvd + kvds],
            tuple(hashlib.sha256(level).digest() for level in levels))


RELEASE_JOBS = 4
_release_archives = threading.local()


def release_source_superseded(job):
    """Rule name when the pack member serves exactly what the loose file holds, else None. A loose file wins its key over a
    packed override (mclib/vfs_index.cpp mountPack), so shipping both stores one picture twice:
      - the same bytes;
      - the same KTX2 texture under another supercompression (the loader reads the levels, not the container framing);
      - the lossless legacy pack of a TGA / PNG: the engine rebuilds the source from the MC2SRC marker and mip 0
        (mclib/ktx2_legacy.cpp legacyBytesFromKtx2). JPEG is left out: decoders differ, the loose JPEG stays the served copy."""
    path, archive, member, legacy = job
    packs = _release_archives.__dict__.setdefault("open", {})
    if archive not in packs:
        packs[archive] = zipfile.ZipFile(archive)
    data = Path(path).read_bytes()
    packed = packs[archive].read(member)
    if data == packed:
        return "disk data → pak"
    if not legacy:
        identity = ktx2_identity(data)
        return "loose KTX2 → Zstd pak twin" if identity is not None and identity == ktx2_identity(packed) else None
    ext = Path(path).suffix.lower()
    if ext not in (".tga", ".png"):
        return None
    try:
        rgba, marker = load_source(data, ext)
        fmt, _, width, height, levels = read_ktx2_levels(packed)
        kvd, kvds = struct.unpack_from("<2I", packed, 56)
    except Exception:
        return None
    same = (fmt in (37, 43) and packed[kvd:kvd + kvds] == kvd_for(marker)
            and rgba.shape == (height, width, 4) and levels[0] == rgba.tobytes())
    return "loose source → lossless pak twin" if same else None


def pack_release_loose(source, root, stock, stock_index, savings, superseded=None):
    """Filter deploy-only assets and keep each retained alias with its target. superseded, when given, receives
    {loose path: rule} for the loose files whose exact content a retained pack member serves."""
    from io import BytesIO
    from release_asset_guard import _inspect, pack_members

    limit = RELEASE_PAK_LIMIT
    units = {}
    with zipfile.ZipFile(source) as archive:
        rejected = set()
        members = []
        dropped = {}  # stored name -> entry of a payload whose own name is excluded
        unsafe = set()  # stored names the content guard refused: no alias may carry those bytes either
        for name, entry in pack_members(archive):
            if name.startswith("mc2pak."):
                continue
            if backup_rule(name):
                rejected.add(name.lower())
                savings["backups"] = savings.get("backups", 0) + entry.file_size
            elif is_release_excluded_sky(name):
                rejected.add(name.lower())
                if name == entry.filename:
                    savings[EXCLUDED_SKY] = savings.get(EXCLUDED_SKY, 0) + entry.compress_size
            elif is_release_excluded_tree_tier(name):
                rejected.add(name.lower())
                if name == entry.filename:
                    savings[EXCLUDED_TREE_TIERS] = savings.get(EXCLUDED_TREE_TIERS, 0) + entry.compress_size
            else:
                with archive.open(entry) as payload:
                    if _inspect(name, payload, reject_archives=True):
                        rejected.add(name.lower())
                        if name == entry.filename:
                            unsafe.add(name.lower())
                    elif name == entry.filename:
                        members.append(entry)
                continue
            if name == entry.filename:
                dropped[name.lower()] = entry

        # rel01 review (Astra 4): an alias is a logical name of its own. When only the stored name is excluded (a tree
        # tier, a sky, a backup name), the payload stays under its first surviving alias and the others point there.
        aliases, orphans = {}, {}
        if "mc2pak.aliases" in archive.namelist():
            for line in archive.read("mc2pak.aliases").splitlines(keepends=True):
                alias, target, _ = line.decode().rstrip("\r\n").split("\t")
                if (alias.lower() in rejected or target.lower() in unsafe
                        or _inspect("mc2pak.aliases", BytesIO(line))):
                    rejected.add(alias.lower())
                elif target.lower() in rejected:
                    orphans.setdefault(target.lower(), []).append((alias, line))
                else:
                    aliases.setdefault(target.lower(), []).append((alias, line))
        stored = {}  # original stored name -> the name the release pack stores the payload under
        for target, names in orphans.items():
            entry = dropped.get(target)
            if entry is None:
                rejected.update(alias.lower() for alias, _ in names)
                continue
            home = names[0][0]
            stored[entry.filename] = home
            members.append(entry)

            def retarget(line, home=home):
                fields = line.decode().rstrip("\r\n").split("\t")
                return "\t".join([fields[0], home.lower(), *fields[2:]]).encode() + b"\n"

            aliases[home.lower()] = [(alias, retarget(line)) for alias, line in names[1:]]

        def name_of(entry):
            return stored.get(entry.filename, entry.filename)

        # The VFS tries loose files before packed overrides at the same rung (mclib/vfs_index.cpp mountPack inserts a
        # pack entry behind every physical loose entry of its key). A packed payload whose every name has a loose file
        # that stays is never served; a loose file whose content the pack serves is the redundant copy instead.
        loose = {rel.lower(): path for path, rel in walk(root)
                 if rel.startswith("data/") and path.stat().st_size}
        names_of = {entry.filename: [name_of(entry)] + [alias for alias, _ in aliases.get(name_of(entry).lower(), ())]
                    for entry in members}
        jobs = {}
        for entry in members:
            for name in names_of[entry.filename]:
                key = release_key(name)
                if key in loose and not is_release_loose_sky_or_burnin(key):
                    jobs[key] = (str(loose[key]), str(source), entry.filename, key != name.lower())
        served = {}
        if jobs:
            with ThreadPoolExecutor(RELEASE_JOBS) as pool:
                served = dict(zip(jobs, pool.map(release_source_superseded, jobs.values())))
        retained = []
        for entry in members:
            names = names_of[entry.filename]
            if all(release_key(name) in loose and not served.get(release_key(name)) for name in names):
                key = release_key(name_of(entry))
                rule = ('shadowed burn-in pak' if key.endswith('.burnin.jpg')
                        else 'shadowed HDR pak' if key.startswith('data/hdr/') else 'shadowed loose pak')
                savings[rule] = savings.get(rule, 0) + entry.compress_size
                continue
            # Each surviving name must fall through to the same stock bytes.
            twins = [stock_index.get(release_key(name)) for name in names]
            if all(twin and (twin.file_size, twin.CRC) == (entry.file_size, entry.CRC) for twin in twins):
                digest = release_pack_digest(archive, entry)
                if all(release_pack_digest(stock, twin) == digest for twin in twins):
                    savings["loose pak → stock pak"] += entry.file_size
                    continue
            retained.append(entry)

        manifest = archive.read("mc2pak.json")
        batch, size = [], 0

        def flush():
            part = len(units) + 1
            rel = "paks/loose.mc2pak" if part == 1 else f"paks/loose-{part}.mc2pak"
            path = root / rel
            names, table = [], []
            with zipfile.ZipFile(path, "w", zipfile.ZIP_ZSTANDARD, compresslevel=3) as pak:
                pak.writestr("mc2pak.json", manifest, compress_type=zipfile.ZIP_STORED)
                for entry in batch:
                    info = zipfile.ZipInfo(name_of(entry), entry.date_time)
                    info.compress_type = zipfile.ZIP_ZSTANDARD
                    info.comment = entry.comment
                    info.file_size = entry.file_size
                    with archive.open(entry) as payload, pak.open(info, "w") as output:
                        shutil.copyfileobj(payload, output, 1 << 20)
                    names.append(name_of(entry))
                    for alias, line in aliases.get(name_of(entry).lower(), ()):
                        names.append(alias)
                        table.append(line)
                if table:
                    pak.writestr("mc2pak.aliases", b"".join(table), compress_type=zipfile.ZIP_STORED)
            if path.stat().st_size >= limit:
                raise ValueError(f"Release pack exceeds size budget: {path}")
            units[rel] = {"sha256": sha256_file(path), "bytes": path.stat().st_size, "members": names}
            batch.clear()

        for entry in retained:
            cost = entry.file_size + entry.file_size // 100 + 1024 + 4 * len(name_of(entry).encode())
            cost += sum(len(line) for _, line in aliases.get(name_of(entry).lower(), ()))
            if cost >= limit:
                raise ValueError(f"Member exceeds release pack budget: {name_of(entry)}")
            if size + cost >= limit:
                flush()
                size = 0
            batch.append(entry)
            size += cost
        if batch:
            flush()
    if superseded is not None:
        superseded.update((loose[key], rule) for key, rule in served.items() if rule)
    print(f"Release loose packs: {len(units)} parts, {len(rejected)} asset names excluded", flush=True)
    return units


def is_release_loose_sky_or_burnin(rel):
    low = rel.lower()
    return (low.startswith('data/hdr/') and low.endswith('.ktx2')
            or low.startswith('data/textures/') and low.endswith('.burnin.jpg'))


EXCLUDED_SKY = "HDRI skies excluded"


RELEASE_SKY_TIER = re.compile(r"data/hdr/[^/]+_(4|8)k\.ktx2")


def is_release_excluded_sky(rel):
    """Owner 12-04 excluded everything under data/hdr (the 16K skies were not visible in play). Owner 12-08 ("yes B and D"):
    each mission's picked sky ships again, but only as the cooked 4K/8K BC6H tiers (tools/cook_sky_tiers.py, names *_4k /
    *_8k .ktx2; the 4K menu/fallback sky is DaySkyHDRI063B_4K.ktx2). Everything else under data/hdr stays out: the 16K
    masters (kept in E:/mc2-live/release-inputs/sky-ship-1/masters-16k), the EXR sources and the licence texts.
    The engine loads the highest tier present (RenderCore/IblHdriRegistry.h hdriTierPath)."""
    low = rel.replace(chr(92), "/").lower()
    return low.startswith("data/hdr/") and RELEASE_SKY_TIER.fullmatch(low) is None


EXCLUDED_TREES = "Updated Trees content excluded"
EXCLUDED_TREE_TIERS = "tree atlases in tgl 256/512/1024 excluded"


def is_release_excluded_tree_tier(rel):
    """Owner 12-04 ("we don't need or use the 1024 tree texture. Or the 256 or 512"): the engine reads object textures
    only from data/tgl/<ObjectTextureSize>/, which defaults to 128 (mclib/bdactor.cpp), so the tree atlases (cp_*, a_cp_*
    and the cook.json receipt) in the 256/512/1024 tiers never load. tgl/32, 64 and 128 and non-tree textures stay."""
    return re.fullmatch(r"data/tgl/(256|512|1024)/((a_)?cp_[^/]+|cook\.json)", rel.replace(chr(92), "/").lower()) is not None


def prune_release_updated_trees(directory):
    """Owner 12-04 ("just nix the trees for now"): the Updated Trees content does not ship in the base. That is every
    data/model_overrides record of class tree (the engine drops those records when the option is off,
    mclib/model_override_registry.cpp tree filter) and each model directory only those records use. The shipped manifest
    keeps the other records, so the option finds no tree record and the stock trees stay. Returns the bytes removed."""
    manifest = directory / "models.json"
    if not manifest.is_file():
        return 0
    models = json.loads(manifest.read_text(encoding="utf-8"))

    def is_tree(record):   # same rule as the engine (model_override_registry.cpp): class = "replaces" text before the first ':'
        replaces = record.get("replaces", "") if isinstance(record, dict) else ""
        return isinstance(replaces, str) and ":" in replaces and replaces.split(":", 1)[0].strip().lower() == "tree"

    # A retained record may name a folder through any asset (a texture, a padded path), so the keep
    # side counts every path-like string; only model files mark a folder as a tree folder.
    def folders(node, out, any_path=False):
        if isinstance(node, dict):
            for value in node.values():
                folders(value, out, any_path)
        elif isinstance(node, list):
            for value in node:
                folders(value, out, any_path)
        elif isinstance(node, str):
            path = node.strip()
            if any_path or path.lower().endswith((".glb", ".gltf", ".ktx2")):
                parts = path.replace(chr(92), "/").split("/")
                if len(parts) > 1 and ".." not in parts and ":" not in parts[0] and parts[0]:
                    out.add(parts[0].lower())
        return out

    trees = [record for record in models["overrides"] if is_tree(record)]
    if not trees:
        return 0
    kept = [record for record in models["overrides"] if not is_tree(record)]
    doomed = folders(trees, set()) - folders(kept, set(), any_path=True)
    removed = 0
    for child in sorted(directory.iterdir()):
        if child.is_dir() and child.name.lower() in doomed:
            for path, _ in list(walk(child)):
                removed += path.stat().st_size
                path.unlink()
            for folder, _, _ in sorted(os.walk(child), key=lambda item: len(item[0]), reverse=True):
                os.rmdir(folder)
    models["overrides"] = kept
    manifest.write_text(json.dumps(models, indent=2) + "\n", encoding="utf-8")
    return removed


def is_unused_release_height(rel):
    return re.fullmatch(r"data/missions/[^/]+\.beauty/visual_height_16x\.r32", rel.lower()) is not None


def dedupe_release_tree_textures(directory):
    manifest = directory / "models.json"
    if not manifest.is_file():
        return 0
    models = json.loads(manifest.read_text(encoding="utf-8"))
    external = set()
    for model in directory.rglob("*"):
        if model.suffix.lower() == ".glb":
            with model.open("rb") as stream:
                magic, version, _, size, kind = struct.unpack("<4sIIII", stream.read(20))
                if (magic, version, kind) != (b"glTF", 2, 0x4E4F534A):
                    raise ValueError(f"Invalid release GLB: {model}")
                gltf = json.loads(stream.read(size))
        elif model.suffix.lower() == ".gltf":
            gltf = json.loads(model.read_text(encoding="utf-8"))
        else:
            continue
        # Protect external image names, including cooked sidecars for legacy URIs.
        for image in gltf.get("images", []):
            uri = image.get("uri", "")
            if uri and not uri.startswith("data:"):
                external.add(Path(unquote(uri).replace("\\", "/")).stem.lower())

    slots = [slot for model in models["overrides"]
             for slot in model.get("materials", {}).get("slots", [])]
    fields = ("normal", "orm", "albedo", "teamMask")
    paths = {slot[field] for slot in slots for field in fields
             if slot.get(field, "").endswith(".ktx2")}
    details = {path.relative_to(directory).as_posix() for path in directory.glob("*/detail/*.ktx2")
               if path.name.lower().endswith(("_normal.ktx2", "_orm.ktx2"))}
    candidates = paths | details
    variants = Counter(name.lower() for name in candidates)
    canonical, aliases = {}, {}
    for name in sorted(candidates, key=lambda name: (name not in paths, name)):
        path = directory / name
        if (Path(name).is_absolute() or ".." in name or ":" in name or "\\" in name
                or variants[name.lower()] > 1 or path.stem.lower() in external or not path.is_file()):
            continue
        data = path.read_bytes()
        if data[:12] != KTX2_MAGIC:
            continue
        _, _, _, _, depth, layers, faces, _, scheme = struct.unpack_from("<9I", data, 12)
        if depth or layers > 1 or faces != 1 or scheme not in (0, 2):
            continue
        dfd, dfds, kvd, kvds = struct.unpack_from("<4I", data, 48)
        _, _, _, _, levels = read_ktx2_levels(data)
        key = (data[12:44], data[dfd:dfd + dfds], data[kvd:kvd + kvds],
               tuple(hashlib.sha256(level).digest() for level in levels))
        winner = canonical.setdefault(key, name)
        if winner != name:
            aliases[name] = winner
    if not aliases:
        return 0
    for slot in slots:
        for field in fields:
            name = slot.get(field, "")
            if name in aliases:
                slot[field] = aliases[name]
    manifest.write_text(json.dumps(models, indent=2) + "\n", encoding="utf-8")
    saved = 0
    for name in aliases:
        path = directory / name
        saved += path.stat().st_size
        path.unlink()
    return saved


def pack_release_base(root, source_paks):
    import mc2pak

    root = Path(root)
    source_paks = Path(source_paks)
    savings = dict.fromkeys(("FST → stock pak", "loose pak → stock pak",
                             "disk data → pak", "campaign data → base"), 0)
    savings[EXCLUDED_TREES] = prune_release_updated_trees(root / "data/model_overrides")
    savings["tree detail mips"] = dedupe_release_tree_textures(root / "data/model_overrides")
    stock = root / "paks/stock.mc2pak"
    stock.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source_paks / "stock.mc2pak", stock)
    with zipfile.ZipFile(stock) as archive:
        index = release_pack_index(archive)
        fsts = list(root.glob("*.fst"))
        if fsts:
            configured = mc2pak.archive_paths(root)
            stock_sources = json.loads(archive.read("mc2pak.json"))["sources"]
            if set(configured) != set(fsts) or len(configured) != len(stock_sources):
                raise ValueError("Stock pak and configured root FSTs cover different archives")
            for fst, source in zip(configured, stock_sources):
                entries = mc2pak.fst_entries(fst)
                if "sha256" not in source:
                    raise ValueError(f"Stock pak records no full digest of {fst.name}; re-pack it")
                if not mc2pak.source_matches(source, fst, entries):
                    raise ValueError(f"Stock pak does not match {fst.name}")
                missing = [entry[3] for entry in entries if mc2pak.key(entry[3]) not in index]
                if missing:
                    raise ValueError(f"Stock pak is missing {fst.name} members: {missing[:10]}")
            savings["FST → stock pak"] = sum(fst.stat().st_size for fst in fsts)
        # Prune loose staging files before using them to shadow packed entries.
        for path, rel in walk(root):
            if not rel.startswith("data/"):
                continue
            if backup_rule(rel):
                savings["backups"] = savings.get("backups", 0) + path.stat().st_size
                path.unlink()
            elif is_unused_release_height(rel):
                savings["unused 16x heights"] = savings.get("unused 16x heights", 0) + path.stat().st_size
                path.unlink()
            elif is_release_excluded_sky(rel):
                savings[EXCLUDED_SKY] = savings.get(EXCLUDED_SKY, 0) + path.stat().st_size
                path.unlink()
            elif is_release_excluded_tree_tier(rel):
                savings[EXCLUDED_TREE_TIERS] = savings.get(EXCLUDED_TREE_TIERS, 0) + path.stat().st_size
                path.unlink()
            else:
                prune_release_file(path, rel)
        superseded = {}
        units = pack_release_loose(source_paks / "loose.mc2pak", root, archive, index, savings, superseded)
        units["paks/stock.mc2pak"] = {
            "sha256": sha256_file(stock), "bytes": stock.stat().st_size,
            "members": list(index),
        }
    with ExitStack() as stack:
        base = release_base_index(root, units, stack)
        for path, rel in walk(root):
            if not packable(rel) or is_release_loose_sky_or_burnin(rel):
                continue
            rule = superseded.get(path) or (release_matches(path, base.get(release_key(rel))) and "disk data → pak")
            if rule:
                savings[rule] = savings.get(rule, 0) + path.stat().st_size
                path.unlink()
    (root / "paks/pack-manifest.json").write_text(
        json.dumps({"schema": "mc2-pack-manifest/2", "units": units,
                    "loose": sorted(rel for _, rel in walk(root) if rel.startswith("data/")),
                    "dedupe_bytes": savings}),
        encoding="utf-8")
    return savings


def release_base_index(root, units, stack):
    base = {}
    for rel in units:
        archive = stack.enter_context(zipfile.ZipFile(root / rel))
        for name, entry in release_pack_index(archive).items():
            base.setdefault(name, []).append((archive, entry))
    return base


def release_matches(path, candidates):
    if not candidates or any(entry.file_size != path.stat().st_size for _, entry in candidates):
        return False
    digest = sha256_file(path)
    return all(release_pack_digest(archive, entry) == digest for archive, entry in candidates)


LOSSLESS_IMG = {'.tga', '.png', '.jpg', '.jpeg'}

def load_srcindex(path):
    if not path:
        return {}
    return json.loads(Path(path).read_text())

def find_source(idx, stem, shape_wh, sidecar_bytes):
    """Lossless source (png / tga, never a decode of a BCn file) of a sidecar found by name in the source index, checked against the
    sidecar picture: same size and PSNR >= 30 dB. Returns (path, ext, psnr) or None."""
    tried = 0
    for path, _sz in idx.get(stem, []):
        ext = os.path.splitext(path)[1].lower()
        if ext not in ('.png', '.tga'):
            continue
        try:
            with Image.open(path) as im:
                if im.size != shape_wh:
                    continue
            rgba, _ = load_source(path, ext)
        except Exception:
            continue
        ok, p = sidecar_agrees(rgba, sidecar_bytes, 30.0)
        if ok:
            return path, ext, p
        tried += 1
        if tried >= 8:
            break
    return None

def stock_twin(z, idx, key):
    """(RGBA8 pixels, member name) of the stock FST member that is the lossless source of the sidecar `key` (same name, .tga / .png)."""
    stem = key.rsplit('.', 1)[0]
    for ext in ('.tga', '.png'):
        name = idx.get(stem + ext)
        if name:
            try:
                return load_source(z.read(name), ext)[0], 'stock.mc2pak:' + name
            except Exception:
                return None
    return None

BC_ON = False   # set by build() / recook(): lossless textures are offered to the BC7 / BC5 recook (tools/assets/bc_cook.py)

def merge_bc_notes(manifest, notes):
    if notes.get('bc_kept'):
        manifest.setdefault('bc_kept', []).extend(notes['bc_kept'])
    for reason, n in notes.get('bc_not_tried', {}).items():
        counts = manifest.setdefault('bc_not_tried', {})
        counts[reason] = counts.get(reason, 0) + n

def note_bc(manifest, rec, rel, r):
    """Record a conversion's format in the manifest; a texture the BC recook refused is listed in bc_kept with the reason."""
    rec['format'] = r.get('format', 'rgba8')
    if rec['format'] != 'rgba8':
        rec['bc'] = r['bc']
    elif r.get('bc_kept'):
        if 'bc' in r:   # encoded and measured, and missed the bar: listed one by one
            manifest.setdefault('bc_kept', []).append({'path': rel, 'reason': r['bc_kept'], 'bc': r['bc']})
        else:           # never offered to the encoder (UI art, tiny textures): counted by reason
            counts = manifest.setdefault('bc_not_tried', {})
            counts[r['bc_kept']] = counts.get(r['bc_kept'], 0) + 1

def converter_fingerprint():
    h = hashlib.sha256(Path(__file__).read_bytes())
    if BC_ON:   # every cache keyed by the converter (loose packs, stock pak, per-texture) follows the BC policy and encoder
        h.update(b'|bc|' + bc_cook_module().cache_id().encode())
    return h.hexdigest()

def loose_cache_key(root, units, srcindex):
    """Everything the loose packs are made from: each unit member's bytes, the earlier pack a re-pack keeps, the converter and the source index."""
    h = hashlib.sha256(converter_fingerprint().encode())
    h.update(str(srcindex).encode() + (b'|' + Path(srcindex).read_bytes() if srcindex and Path(srcindex).is_file() else b''))
    for (name, pakrel), files in sorted(units.items()):
        h.update(f'\n{name}|{pakrel}'.encode())
        for rel, key in sorted(files):
            h.update(f'\n{rel}|{key}|{sha256_file(root / rel)}'.encode())
        old = root / pakrel   # only what an earlier pack holds beyond the loose files matters: the rest is rebuilt from them
        if old.is_file():
            mine = {k.lower() for _r, k in files}
            with zipfile.ZipFile(old) as oz:
                for i in sorted(oz.infolist(), key=lambda i: i.filename):
                    base = i.filename.lower()[:-5] if i.filename.lower().endswith('.ktx2') else i.filename.lower()
                    if i.filename.lower() not in mine and base not in mine:
                        h.update(f'|old|{i.filename}|{i.CRC}|{i.file_size}'.encode())
    return h.hexdigest()[:32]

def build(root, out_root, jobs=4, srcindex=None, cache=None, bc=False):
    """cache: a directory that keeps the converted loose packs (keyed by their inputs) and the converted stock pak (keyed by its FST
    manifest), so a deploy whose inputs did not change reuses them instead of re-converting. bc: textures that meet the quality bar
    are packed as BC7 / BC5 instead of RGBA8 (needs the bcenc binary)."""
    global BC_ON
    BC_ON = bool(bc)
    root, out_root = Path(root), Path(out_root)
    cache = Path(cache) if cache else None
    idx = load_srcindex(srcindex)
    units = pack_units(root)
    manifest = {'schema': 'mc2-pack-manifest/2', 'units': {}, 'converted': {}, 'lossy_only': [], 'skipped': [], 'dropped': {}, 'remove': {}}
    loose_dir = cache / 'loose' / loose_cache_key(root, units, srcindex) if cache else None
    with pak_cache_entry(loose_dir) if loose_dir else nullcontext(None) as reserve:
        return _build_loose(root, out_root, jobs, srcindex, cache, idx, units, manifest, loose_dir, reserve)

def _build_loose(root, out_root, jobs, srcindex, cache, idx, units, manifest, loose_dir, reserve):
    if loose_dir and (loose_dir / 'part.json').is_file():
        manifest = json.loads((loose_dir / 'part.json').read_text(encoding='utf-8'))
        for pakrel in manifest['units']:
            (out_root / pakrel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(loose_dir / pakrel, out_root / pakrel)
        print(f'loose packs reused from cache {loose_dir.name}', flush=True)
        build_stock(root, out_root, manifest, jobs, cache)
        return _finish(out_root, manifest)
    stage = out_root / '_stage'
    work, meta = [], []
    stock_pak = root / 'paks' / 'stock.mc2pak'
    stock_z = zipfile.ZipFile(stock_pak) if stock_pak.is_file() else None
    stock_idx = {i.filename.lower(): i.filename for i in stock_z.infolist()} if stock_z else {}
    for (name, pakrel), files in sorted(units.items()):
        keys = {k.lower(): rel for rel, k in files}
        for rel, key in files:
            ext = Path(rel).suffix.lower()
            low = key.lower()
            if any(m in '/' + low for m in SCRATCH_MARKS):
                manifest['dropped'][rel] = 'scratch'
                continue
            if ext in LOSSLESS_IMG:
                sc = keys.get(low.rsplit('.', 1)[0] + '.ktx2')
                work.append({'src': str(root / rel), 'ext': ext, 'dst': str(stage / (rel + '.ktx2')), 'legacy_alias': True,
                             'sidecar_path': str(root / sc) if sc else None})
                meta.append((name, pakrel, rel, key + '.ktx2', 'colocated-source', sc))
            elif ext == '.ktx2':
                stem = low.rsplit('.', 1)[0]
                data = (root / rel).read_bytes()
                try:
                    fmt, sc_, w, h, _ = read_ktx2_levels(data)
                except Exception as e:
                    manifest['lossy_only'].append({'path': rel, 'format': 'unreadable', 'reason': str(e)})
                    continue
                if fmt in (37, 43):
                    # Direct sidecar readers need this key and its authored mip chain,
                    # independently of the legacy source-name conversion above.
                    work.append({'src': str(root / rel), 'ext': '.ktx2', 'dst': str(stage / rel), 'legacy_alias': False, 'srgb': fmt == 43,
                                 'kvd': ktx2_kvd(data)})   # the MC2SRC marker the engine rebuilds the legacy TGA from
                    meta.append((name, pakrel, rel, key, 'self-lossless', None))
                    continue
                if any(stem + e in keys for e in LOSSLESS_IMG):
                    continue   # lossy sidecars are replaced by their source image
                twin = stock_twin(stock_z, stock_idx, low) if fmt in DXGI else None
                if twin:   # the stock FST holds the lossless TGA of this lossy sidecar: the sidecar goes, the TGA key serves it
                    ok, p = sidecar_agrees(twin[0], data, 30.0)
                    if ok:
                        manifest['dropped'][rel] = f'lossy sidecar (psnr {round(p, 2)}) of stock {twin[1]}; the lossless pack of the stock source replaces it'
                    else:
                        manifest['lossy_only'].append({'path': rel, 'format': f'ktx2 vk{fmt} {w}x{h}', 'reason': f'psnr {round(p, 2)} vs stock {twin[1]}: separate art with no lossless source'})
                    continue
                found = find_source(idx, os.path.basename(stem), (w, h), data) if fmt in DXGI else None
                if found:
                    work.append({'src': found[0], 'ext': found[1], 'dst': str(stage / rel), 'legacy_alias': False, 'srgb': fmt == 146,
                                 'sidecar_path': str(root / rel)})
                    meta.append((name, pakrel, rel, key, 'indexed-source', found[0]))
                else:
                    manifest['lossy_only'].append({'path': rel, 'format': f'ktx2 vk{fmt} {w}x{h}', 'reason': 'no lossless source found'})
    for job, m in zip(work, meta):
        job.update(key=m[2], bc=BC_ON)
    if cache:
        conv_fp = converter_fingerprint()
        for job in work:
            job.update(tex_cache=str(cache / 'tex'), conv_fp=conv_fp)
    with ProcessPoolExecutor(jobs) as ex:
        results = list(ex.map(convert_one, work, chunksize=8))
    done = {}
    for (name, pakrel, rel, newkey, kind, extra), job, r in zip(meta, work, results):
        if r is None or 'skip' in r:
            manifest['skipped'].append({'path': rel, 'reason': (r or {}).get('skip', 'kept')})
            continue
        rec = {'ktx2': f'{pakrel}:{newkey}', 'source_kind': kind, 'source': job['src'] if kind == 'indexed-source' else rel,
               'pixels_sha256': r['pixels_sha256'], 'ktx2_sha256': r['ktx2_sha256'], 'marker': r['marker']}
        note_bc(manifest, rec, rel, r)
        if kind == 'self-lossless':
            rec['source'] = rel + ' (lossless ktx2 re-encoded, no source art exists)'
        if 'sidecar_psnr' in r:
            rec['sidecar_psnr'] = r['sidecar_psnr']
        if kind == 'colocated-source' and extra:
            if r.get('sidecar_superseded'):
                manifest['dropped'][extra] = f'lossy sidecar of {rel} (psnr {r["sidecar_psnr"]}); replaced by the lossless pack of the source'
            else:
                manifest['lossy_only'].append({'path': extra, 'format': 'ktx2 sidecar differs from its source image',
                                               'reason': f'psnr {r["sidecar_psnr"]} vs {rel}: separate art with no lossless source'})
        manifest['converted'][rel] = rec
        done[rel] = job['dst']
    for rel in done:
        manifest['dropped'].pop(rel, None)
    for (name, pakrel), files in sorted(units.items()):
        members = []
        for rel, key in sorted(files, key=lambda t: t[1].lower()):
            manifest['remove'][rel] = sha256_file(root / rel)   # apply_pack deletes a superseded file only while it still has this hash
            if rel in manifest['dropped']:
                continue
            if rel in done:
                members.append((manifest['converted'][rel]['ktx2'].split(':', 1)[1], done[rel], None))
            else:
                members.append((key, root / rel, None))
        old = root / pakrel   # a re-pack keeps what an earlier pack of this unit holds; files still loose override it
        if old.is_file():
            have = {m[0].lower() for m in members}
            with zipfile.ZipFile(old) as oz:
                names = [i.filename for i in oz.infolist() if not i.filename.startswith('mc2pak.')]
                if 'mc2pak.aliases' in oz.namelist():
                    names += [ln.split('\t')[0] for ln in oz.read('mc2pak.aliases').decode().splitlines()]
                members += [(k, zread(oz, k), None) for k in names if k.lower() not in have]
        members.sort(key=lambda t: t[0].lower())
        pk = out_root / pakrel
        pack_zip(pk, members, name)
        manifest['units'][pakrel] = {'sha256': sha256_file(pk), 'bytes': pk.stat().st_size, 'files': len(members)}
        print(f'packed {pakrel}: {len(members)} files, {pk.stat().st_size >> 20} MB', flush=True)
    if loose_dir:
        reserve(sum((out_root / rel).stat().st_size for rel in manifest['units']) + len(json.dumps(manifest)))
        for pakrel in manifest['units']:
            (loose_dir / pakrel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(out_root / pakrel, loose_dir / pakrel)
        (loose_dir / 'part.json').write_text(json.dumps(manifest), encoding='utf-8')   # written last: a half-written entry is a miss
    build_stock(root, out_root, manifest, jobs, cache)
    shutil.rmtree(stage, ignore_errors=True)
    _finish(out_root, manifest)

def _finish(out_root, manifest):
    manifest['remove'] = dict(sorted(manifest['remove'].items()))
    (out_root / 'pack-manifest.json').write_text(json.dumps(manifest, indent=0))
    print(f"converted {len(manifest['converted'])}, lossy-only {len(manifest['lossy_only'])}, skipped {len(manifest['skipped'])}, dropped {len(manifest['dropped'])}")

def build_stock(root, out_root, manifest, jobs, cache=None):
    src = root / 'paks' / 'stock.mc2pak'
    if not src.is_file():
        return
    entry = None
    if cache:
        with zipfile.ZipFile(src) as z:
            entry = cache / 'stock' / hashlib.sha256(converter_fingerprint().encode() + z.read('mc2pak.json')).hexdigest()[:32]
    with pak_cache_entry(entry) if entry else nullcontext(None) as reserve:
        return _build_stock(root, out_root, manifest, jobs, cache, reserve)

def _build_stock(root, out_root, manifest, jobs, cache, reserve):
    """paks/stock.mc2pak mirrors the FST archives (its manifest hash-binds it to them). Rebuild it with each TGA / PNG / JPG member
    replaced by its lossless '<name>.tga.ktx2'; every other member, its source comment and the manifest stay byte-for-byte."""
    src = root / 'paks' / 'stock.mc2pak'
    if not src.is_file():
        return
    work, metas, passthrough = [], [], []
    with zipfile.ZipFile(src) as z:
        man_bytes = z.read('mc2pak.json')
        # The source pack's alias rows (duplicate FST members) are names the engine serves: they survive the rebuild.
        src_aliases = z.read('mc2pak.aliases').decode().splitlines() if 'mc2pak.aliases' in z.namelist() else []
        hit = None
        if cache:   # the stock pak's manifest hash-binds it to the FST set: unchanged key = unchanged source pak
            hit = cache / 'stock' / hashlib.sha256(converter_fingerprint().encode() + man_bytes).hexdigest()[:32]
            if (hit / 'part.json').is_file():
                part = json.loads((hit / 'part.json').read_text(encoding='utf-8'))
                out = out_root / 'paks' / 'stock.mc2pak'
                out.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(hit / 'stock.mc2pak', out)
                manifest['converted'].update(part['converted'])
                manifest['skipped'] += part['skipped']
                merge_bc_notes(manifest, part.get('bc_notes', {}))
                manifest['units']['paks/stock.mc2pak'] = {'sha256': sha256_file(out), 'bytes': out.stat().st_size, 'files': part['files']}
                print(f'packed paks/stock.mc2pak reused from cache {hit.name}', flush=True)
                return
        for i in z.infolist():
            if i.filename.startswith('mc2pak.'):
                continue
            ext = Path(i.filename).suffix.lower()
            data = z.read(i)
            if ext in LOSSLESS_IMG:
                work.append({'src': data, 'ext': ext, 'dst': str(out_root / '_stage' / 'stock' / (i.filename + '.ktx2')), 'legacy_alias': True,
                             'key': i.filename, 'bc': BC_ON})
                metas.append(i)
            else:
                passthrough.append((i.filename, data, i.comment))
    if cache:
        conv_fp = converter_fingerprint()
        for job in work:
            job.update(tex_cache=str(cache / 'tex'), conv_fp=conv_fp)
    with ProcessPoolExecutor(jobs) as ex:
        results = list(ex.map(convert_one, work, chunksize=8))
    members = list(passthrough)
    notes = {}
    for i, job, r in zip(metas, work, results):
        if r is None or 'skip' in r:
            manifest['skipped'].append({'path': 'stock.mc2pak:' + i.filename, 'reason': (r or {}).get('skip', 'kept')})
            members.append((i.filename, z_read(src, i.filename), i.comment))
            continue
        rec = {
            'ktx2': f'paks/stock.mc2pak:{i.filename}.ktx2', 'source_kind': 'stock-fst-member', 'source': 'stock.mc2pak:' + i.filename,
            'pixels_sha256': r['pixels_sha256'], 'ktx2_sha256': r['ktx2_sha256'], 'marker': r['marker']}
        note_bc(notes, rec, 'stock.mc2pak:' + i.filename, r)
        manifest['converted']['stock.mc2pak:' + i.filename] = rec
        members.append((i.filename + '.ktx2', Path(job['dst']), i.comment))
    merge_bc_notes(manifest, notes)
    members.sort(key=lambda t: t[0].lower())
    out = out_root / 'paks' / 'stock.mc2pak'
    pack_zip(out, members, 'stock', man_bytes, carried_stock_aliases(src_aliases, {k.lower() for k, _s, _c in members}))
    manifest['units']['paks/stock.mc2pak'] = {'sha256': sha256_file(out), 'bytes': out.stat().st_size, 'files': len(members)}
    print(f'packed paks/stock.mc2pak: {len(members)} files, {out.stat().st_size >> 20} MB', flush=True)
    if hit:
        reserve(out.stat().st_size + len(json.dumps(manifest)))
        hit.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(out, hit / 'stock.mc2pak')
        part = {'files': len(members), 'skipped': [e for e in manifest['skipped'] if str(e['path']).startswith('stock.mc2pak:')],
                'converted': {k: v for k, v in manifest['converted'].items() if k.startswith('stock.mc2pak:')}, 'bc_notes': notes}
        (hit / 'part.json').write_text(json.dumps(part), encoding='utf-8')

def carried_stock_aliases(lines, stored):
    """Source alias rows for the rebuilt stock pack; a row whose target became '<target>.ktx2' follows it under '<name>.ktx2'."""
    out = []
    for line in lines:
        name, target, fst = line.split('\t')
        if target.lower() + '.ktx2' in stored:
            name, target = name + '.ktx2', target + '.ktx2'
        out.append(f'{name.lower()}\t{target.lower()}\t{fst}\n')
    return out

def z_read(path, name):
    with zipfile.ZipFile(path) as z:
        return z.read(name)

def recook(root, out_root, jobs=4, cache=None):
    """Recook the lossless textures of root/paks/loose.mc2pak and root/paks/stock.mc2pak to BC7 / BC5 where they meet the quality bar
    (bc_cook.LIMITS); every other member, alias row, comment and manifest stays as it was, and a texture that misses the bar keeps its
    original bytes and is listed in the manifest's bc_kept with the reason. root is only read."""
    global BC_ON
    BC_ON = True
    root, out_root = Path(root), Path(out_root)
    cache = Path(cache) if cache else None
    manifest = {'schema': 'mc2-pack-manifest/2', 'units': {}, 'converted': {}, 'lossy_only': [], 'skipped': [], 'dropped': {}, 'remove': {},
                'recook': bc_cook_module().POLICY}
    recook_loose(root, out_root, manifest, jobs, cache)
    build_stock(root, out_root, manifest, jobs, cache)
    shutil.rmtree(out_root / '_stage', ignore_errors=True)
    _finish(out_root, manifest)

def recook_loose(root, out_root, manifest, jobs, cache=None):
    src = root / 'paks' / 'loose.mc2pak'
    if not src.is_file():
        return
    work, metas, members = [], [], []
    with zipfile.ZipFile(src) as z:
        man_bytes = z.read('mc2pak.json')
        aliases = z.read('mc2pak.aliases').decode().splitlines(keepends=True) if 'mc2pak.aliases' in z.namelist() else []
        for i in z.infolist():
            if i.filename.startswith('mc2pak.'):
                continue
            head = z.open(i).read(4096) if i.filename.lower().endswith('.ktx2') else b''
            fmt = struct.unpack_from('<I', head, 12)[0] if head[:12] == KTX2_MAGIC else None
            if fmt in (37, 43):
                data = z.read(i)
                work.append({'src': data, 'ext': '.ktx2', 'dst': str(out_root / '_stage' / 'loose' / i.filename), 'legacy_alias': False,
                             'srgb': fmt == 43, 'kvd': ktx2_kvd(data), 'key': i.filename, 'bc': True})
                metas.append(i)
            else:
                members.append((i.filename, (lambda n=i.filename: z_read(src, n)), i.comment))
    if cache:
        conv_fp = converter_fingerprint()
        for job in work:
            job.update(tex_cache=str(cache / 'tex'), conv_fp=conv_fp)
    work_order = sorted(range(len(work)), key=lambda k: -len(work[k]['src']))   # the big maps first: the pool never ends on one
    with ProcessPoolExecutor(jobs) as ex:
        out = list(ex.map(convert_one, [work[k] for k in work_order], chunksize=1))
    results = [None] * len(work)
    for k, r in zip(work_order, out):
        results[k] = r
    notes = {}
    for i, job, r in zip(metas, work, results):
        if r is None or 'skip' in r:
            manifest['skipped'].append({'path': i.filename, 'reason': (r or {}).get('skip', 'kept')})
            members.append((i.filename, (lambda n=i.filename: z_read(src, n)), i.comment))
            continue
        rec = {'ktx2': f'paks/loose.mc2pak:{i.filename}', 'source_kind': 'lossless-pack-member', 'source': 'paks/loose.mc2pak:' + i.filename,
               'pixels_sha256': r['pixels_sha256'], 'ktx2_sha256': r['ktx2_sha256'], 'marker': r['marker']}
        note_bc(notes, rec, i.filename, r)
        manifest['converted'][i.filename] = rec
        # a texture that stays lossless keeps the member's own bytes
        members.append((i.filename, Path(job['dst']) if rec['format'] != 'rgba8' else (lambda n=i.filename: z_read(src, n)), i.comment))
    merge_bc_notes(manifest, notes)
    members.sort(key=lambda t: t[0].lower())
    out_pak = out_root / 'paks' / 'loose.mc2pak'
    pack_zip(out_pak, members, 'loose', man_bytes, aliases)
    manifest['units']['paks/loose.mc2pak'] = {'sha256': sha256_file(out_pak), 'bytes': out_pak.stat().st_size, 'files': len(members)}
    print(f'recooked paks/loose.mc2pak: {len(members)} files, {out_pak.stat().st_size >> 20} MB', flush=True)

def zread(z, key):
    """Member bytes, following the pack's mc2pak.aliases table (duplicate-content names have no member of their own)."""
    try:
        return z.read(key)
    except KeyError:
        for line in z.read('mc2pak.aliases').decode().splitlines():
            name, target, _src = line.split('\t')
            if name.lower() == key.lower():   # the engine keys are lowercase; the stored member keeps its case
                lower = {i.filename.lower(): i.filename for i in z.infolist()}
                return z.read(lower[target.lower()])
        raise

def verify(root, out_root, jobs=1):
    """Round trip, from the SOURCE: every converted texture decodes (KTX2 Zstd -> RGBA8 mips) to exactly the source's pixels and mip chain,
    and the legacy bytes the engine rebuilds decode to the same pixels. Every texture is still checked; jobs only splits the list
    across processes (a serial verify was ~200 s of every v0.4 deploy)."""
    root, out_root = Path(root), Path(out_root)
    items = sorted(json.loads((out_root / 'pack-manifest.json').read_text())['converted'].items())
    jobs = max(1, min(int(jobs or 1), len(items) or 1))
    if jobs == 1:
        n, bad = _verify_chunk(root, out_root, items)
    else:
        with ProcessPoolExecutor(jobs) as ex:
            parts = list(ex.map(_verify_chunk, [root] * jobs, [out_root] * jobs, [items[i::jobs] for i in range(jobs)]))
        n, bad = sum(p[0] for p in parts), sorted(r for p in parts for r in p[1])
    for rel in bad:
        print('MISMATCH', rel)
    print(f'verify: {n} textures, {len(bad)} mismatches')
    return 1 if bad else 0

def _verify_chunk(root, out_root, items):
    bad, n = [], 0
    zips = {}
    stock = zipfile.ZipFile(root / 'paks' / 'stock.mc2pak') if (root / 'paks' / 'stock.mc2pak').is_file() else None
    for rel, c in items:
        pakrel, key = c['ktx2'].split(':', 1)
        z = zips.get(pakrel) or zips.setdefault(pakrel, zipfile.ZipFile(out_root / pakrel))
        data = zread(z, key)
        fmt, sc, w, h, raws = read_ktx2_levels(data)
        bc = c.get('format', 'rgba8') != 'rgba8'
        ok = fmt in (141, 145, 146) if bc else fmt in (37, 43) and sc == 2
        kind = c['source_kind']
        if kind == 'stock-fst-member':
            ref_rgba, marker = load_source(stock.read(rel.split(':', 1)[1]), os.path.splitext(rel)[1].lower())
            ref = mip_chain(ref_rgba)
        elif kind == 'self-lossless':
            ref, _ = ktx2_to_levels((root / rel).read_bytes())
        elif kind == 'lossless-pack-member':
            with zipfile.ZipFile(root / 'paks' / 'loose.mc2pak') as lz:
                ref, _ = ktx2_to_levels(zread(lz, rel))
        elif kind == 'indexed-source':
            ref_rgba, marker = load_source(c['source'], os.path.splitext(c['source'])[1].lower())
            ref = mip_chain(ref_rgba)
        else:
            ref_rgba, marker = load_source(root / rel, os.path.splitext(rel)[1].lower())
            ref = mip_chain(ref_rgba)
            ok = ok and (bc or legacy_roundtrip(data, root / rel, ref_rgba, marker))
        if bc:   # a recooked texture matches its lossless source within the policy bar, over the whole chain
            cook = bc_cook_module()
            ok = ok and len(ref) == len(raws) and cook.is_recook(data[:4096])
            if ok:
                dec = [cook.decode_level(fmt, r.shape[1], r.shape[0], x) for r, x in zip(ref, raws)]
                ok = cook.judge(cook.measure(ref, dec, cook.classify(rel.split(':', 1)[-1]))) is None
        else:
            ok = ok and len(ref) == len(raws) and all(r.tobytes() == x for r, x in zip(ref, raws))
        if not ok:
            bad.append(rel)
        n += 1
    return n, bad

def legacy_rebuild(ktx2):
    """Rebuild the legacy TGA / PNG bytes from the KTX2 alone, the way mclib/ktx2_legacy.cpp does: its MC2SRC marker picks the kind,
    channel count and descriptor. None when the engine would also fail (no marker, unknown kind, bad channel count)."""
    import io
    try:
        fmt, sc, w, h, raws = read_ktx2_levels(ktx2)
        kvd = ktx2_kvd(ktx2)
    except Exception:
        return None
    parts = kvd_marker(kvd).split()
    if len(parts) < 2 or not parts[1].isdigit() or int(parts[1]) == 0 or (len(parts) > 2 and not parts[2].isdigit()):
        return None
    kind, n, desc = parts[0], int(parts[1]), int(parts[2]) if len(parts) > 2 else 0
    if fmt not in (37, 43) or len(raws[0]) != w * h * 4:
        return None
    a = np.frombuffer(raws[0], np.uint8).reshape(h, w, 4)
    if kind == 'tga':
        if n not in (8, 24, 32):
            return None
        rows = a if desc & 0x20 else a[::-1]
        px = rows[..., [2, 1, 0, 3]] if n == 32 else rows[..., [0]] if n == 8 else rows[..., [2, 1, 0]]
        return bytes([0, 0, 3 if n == 8 else 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, w & 255, w >> 8, h & 255, h >> 8, n, desc & 255]) + np.ascontiguousarray(px).tobytes()
    if kind in ('png', 'jpg') and n in (3, 4):
        buf = io.BytesIO()
        Image.fromarray(a[..., :n], 'RGBA' if n == 4 else 'RGB').save(buf, 'PNG')
        return buf.getvalue()
    return None

def legacy_roundtrip(ktx2, source_path, ref_rgba, src_marker=None):
    """What the engine hands a legacy reader of the packed texture: rebuilt from the OUTPUT's own MC2SRC marker, decoded, and compared
    with the source's pixels. The marker must also equal the source's (kind, channels/bpp, descriptor)."""
    import io
    rebuilt = legacy_rebuild(ktx2)
    if rebuilt is None:
        return False
    if src_marker is None:
        src_marker = load_source(source_path, Path(source_path).suffix.lower())[1]
    out_marker = kvd_marker(ktx2_kvd(ktx2)).split()
    want = src_marker.split()
    if out_marker[:1] != want[:1] or out_marker[1:3] != want[1:3]:
        return False
    with Image.open(io.BytesIO(rebuilt)) as im:
        im.load()
        got = np.asarray(im.convert('RGBA'))
    return got.shape == ref_rgba.shape and bool((got == ref_rgba).all())

# ---------------------------------------------------------------- release gate

# Debts still open after the texture work. Each is counted in the gate output; --strict fails on them too.
KNOWN_LEGACY = {
    'ktx2-not-lossless': 'BC5/BC6H/BC7 or Basis sidecar with no lossless source art found on disk: listed for the owner in pack-manifest.json lossy_only',
    'legacy-palette-tga': 'colour-mapped 8-bit TGAs (terrain masks): the palette cannot ride the RGBA8 KTX2 round trip yet',
    'legacy-mesh': 'stock/mod .tgl meshes: no glb exporter + importer round trip for the TG_MultiShape format yet',
    'legacy-audio': 'WAV: no lossless modern audio loader (FLAC) in the engine yet',
    'loose-movie': 'movies stay loose: Platform/mc2video.cpp hands FFmpeg a native path, so a pack member cannot be opened (needs an AVIO reader)',
    'packet-archive-loose': '.pak packet archives left on disk',
}
LOSSLESS_VK = {37, 43, 97, 109}   # RGBA8 UNORM/SRGB, RGBA16F, RGBA32F

def gate(root, strict=False):
    """Release gate. Offenders: engine-loaded content loose on disk, and legacy-format or lossy content inside packs. Open-debt categories
    (KNOWN_LEGACY) are listed with counts and pass unless --strict. rc 1 on any other offender (or any offender with --strict)."""
    root = Path(root)
    offenders = []
    for p, rel in walk(root):
        low = rel.lower()
        ext = p.suffix.lower()
        if not packable(rel):
            continue   # stays loose by design: native-path readers (see packable)
        offenders.append((rel, 'packet-archive-loose' if ext == PACKET_ARCHIVE else 'loose-movie' if ext in ('.bik', '.mp4', '.mkv', '.webm') else 'loose'))
    for pk in sorted(root.glob('mods/*/mod.mc2pak')) + sorted(root.glob('paks/*.mc2pak')):
        rp = pk.relative_to(root).as_posix()
        with zipfile.ZipFile(pk) as z:
            for i in z.infolist():
                ext = Path(i.filename).suffix.lower()
                name = f'{rp}:{i.filename}'
                if any(m in '/' + i.filename.lower() for m in SCRATCH_MARKS):
                    offenders.append((name, 'scratch-temp'))
                elif ext in TEX_LEGACY:
                    head = z.open(i).read(18)
                    offenders.append((name, 'legacy-palette-tga' if ext == '.tga' and len(head) > 2 and head[2] == 1 else 'legacy-texture'))
                elif ext == '.ktx2':
                    head = z.open(i).read(4096)
                    fmt, ts, w, hh, d, ly, fc, lv, sc = struct.unpack_from('<IIIIIIIII', head, 12)
                    recooked = fmt in (141, 145, 146) and bc_cook_module().is_recook(head)   # BC with a lossless source behind it, measured at cook time
                    if (fmt not in LOSSLESS_VK or sc != 2) and not recooked:
                        offenders.append((name, 'ktx2-not-lossless'))
                elif ext in MESH_LEGACY:
                    offenders.append((name, 'legacy-mesh'))
                elif ext in AUDIO_LEGACY:
                    offenders.append((name, 'legacy-audio'))
    unknown = [(n, k) for n, k in offenders if k not in KNOWN_LEGACY]
    shown = offenders if strict else unknown
    for n, k in shown[:200]:
        print(f'OFFENDER {k}: {n}')
    if len(shown) > 200:
        print(f'... {len(shown) - 200} more')
    by = Counter(k for _, k in offenders)
    for k, n in sorted(by.items()):
        print(f'  {k}: {n}' + (f'  (open debt: {KNOWN_LEGACY[k]})' if k in KNOWN_LEGACY else ''))
    print(f'gate: {len(unknown)} unknown offenders, {len(offenders)} total' + (' (strict)' if strict else ''))
    return 1 if (offenders if strict else unknown) else 0

def rt_dump(root, out_root, dest, n=40):
    """Writes n sampled converted textures as N.ktx2 + N.raw (the source's RGBA8 mip chain) for the C++ KtxLoader round-trip test."""
    out_root, dest = Path(out_root), Path(dest)
    dest.mkdir(parents=True, exist_ok=True)
    man = json.loads((out_root / 'pack-manifest.json').read_text())
    recs = [(r, c) for r, c in sorted(man['converted'].items()) if c['source_kind'] in ('colocated-source', 'indexed-source')]
    step = max(1, len(recs) // n)
    for i, (rel, c) in enumerate(recs[::step][:n]):
        pakrel, key = c['ktx2'].split(':', 1)
        with zipfile.ZipFile(out_root / pakrel) as z:
            (dest / f'{i}.ktx2').write_bytes(z.read(key))
        src = c['source'] if c['source_kind'] == 'indexed-source' else Path(root) / rel
        a, _ = load_source(src, os.path.splitext(str(src))[1].lower())
        (dest / f'{i}.raw').write_bytes(b''.join(l.tobytes() for l in mip_chain(a)))
    print(f'rt-dump: {min(n, len(recs[::step]))} pairs -> {dest}')

def selftest():
    """Synthetic install: the gate fails on loose legacy textures, passes once packed, and the round trip is exact."""
    import tempfile, subprocess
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
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import apply_pack
        # The pin (scripts/pak-pin.json, 73310fc252) guards the game's paks; this packs a scratch install made above (as scripts/tests/conftest.py does).
        os.environ['MC2_PAK_PIN_FILE'] = 'none'
        assert apply_pack.main([str(dst), str(packs), '--clone-from', str(src)]) == 0
        assert gate(dst) == 0, 'gate must pass on the packed install'
        assert gate(dst, True) == 0, 'strict gate must pass on a fully converted install'
        assert not (dst / 'data/tgl/128/a.tga').exists() and (dst / 'paks/loose.mc2pak').is_file()
        assert (src / 'data/tgl/128/a.tga').is_file(), 'the source install is untouched'
    print('selftest: PASS')
    return 0

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('inventory'); p.add_argument('install'); p.add_argument('--out', default='inventory.json')
    p = sub.add_parser('build'); p.add_argument('install'); p.add_argument('out_root'); p.add_argument('-j', type=int, default=4)
    p.add_argument('--srcindex', help='JSON {lowercase stem: [[path, bytes], ...]} of lossless source art found on disk')
    p.add_argument('--bc', action='store_true', help='pack textures that meet the quality bar as BC7 / BC5 (needs the bcenc binary)')
    p = sub.add_parser('recook', help='recook the lossless textures of <install>/paks/{loose,stock}.mc2pak to BC7 / BC5 into <out-root>/paks')
    p.add_argument('install'); p.add_argument('out_root'); p.add_argument('-j', type=int, default=4); p.add_argument('--cache')
    p = sub.add_parser('verify'); p.add_argument('install'); p.add_argument('out_root')
    sub.add_parser('selftest')
    p = sub.add_parser('rt-dump'); p.add_argument('install'); p.add_argument('out_root'); p.add_argument('dest'); p.add_argument('-n', type=int, default=40)
    p = sub.add_parser('gate'); p.add_argument('install'); p.add_argument('--strict', action='store_true')
    p = sub.add_parser('release'); p.add_argument('install'); p.add_argument('source_paks')
    a = ap.parse_args(argv)
    if a.cmd == 'inventory': inventory(a.install, a.out); return 0
    if a.cmd == 'build': build(a.install, a.out_root, a.j, a.srcindex, bc=a.bc); return 0
    if a.cmd == 'recook': recook(a.install, a.out_root, a.j, a.cache); return 0
    if a.cmd == 'release': pack_release_base(a.install, a.source_paks); return 0
    if a.cmd == 'selftest': return selftest()
    if a.cmd == 'rt-dump': rt_dump(a.install, a.out_root, a.dest, a.n); return 0
    if a.cmd == 'verify': return verify(a.install, a.out_root)
    return gate(a.install, a.strict)

if __name__ == '__main__':
    sys.exit(main())
