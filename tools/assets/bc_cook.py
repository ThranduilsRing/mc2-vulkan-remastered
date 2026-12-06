"""Max-quality BC7 / BC5 recook of lossless RGBA8 mip chains, with a quality gate that keeps a texture lossless when BC cannot
match it.

WHAT: one lossless chain in -> a BC7 (colour, data maps) or BC5 (normals) KTX2 out, or a refusal with the reason.
WHY: the lossless RGBA8 sidecars are the source of truth (owner 12-01: keep BC at full quality, normals BC5, full mips, no
quick mode). Looks are never traded (owner 11-27): every cook is measured against its source and kept lossless when it
misses the bar, so a texture class that bands or smears stays RGBA8 and is listed in the pack manifest with the reason.

Format flags follow the lossless source: vkFormat 37 (UNORM) becomes BC7_UNORM (145), 43 (sRGB) becomes BC7_SRGB (146). The
legacy art is sampled as raw sRGB bytes at gamma 1.0 (tools/content_pipeline/texcook.py role contract), so the BC flag must
not differ from the RGBA8 flag it replaces or the picture changes. Normals are linear BC5 (141).

Container: KTX2 with stored (not Zstd-supercompressed) level data. The mc2pak ZIP already Zstd-compresses its members, so a
second inner Zstd pass would only add a decompress step to every upload.
"""
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

POLICY = 'mc2-bc-recook/1'
KTX2_MAGIC = b'\xabKTX 20\xbb\r\n\x1a\n'
VK_BC5, VK_BC7, VK_BC7_SRGB = 141, 145, 146
DXGI = {VK_BC5: 83, VK_BC7: 98, VK_BC7_SRGB: 99}

# Scene textures only. UI / HUD art (data/art, multiplayer insignia, movies) is decoded to RGBA8 on the CPU at load, so BC buys no
# upload or VRAM saving there and text / pixel-art edges are where block codecs show.
BC_ROOTS = ('data/textures/', 'data/tgl/', 'data/terrain_layers/', 'data/vegetation/', 'data/model_overrides/')
# Normals go to BC5 only where the loader rebuilds Z from the two channels: the prop / vehicle material maps
# (GameOS/gameos/gos_prop_material_cpu.h). The terrain layer arrays read RGBA8 normals and keep them.
BC5_NORMAL_ROOTS = ('data/textures/vehicle_pbr/', 'data/model_overrides/')
MIN_EDGE = 64   # smaller textures cost nothing on disk and are the most exposed to 4x4 blocks
MIP_GATE_EDGE = 64   # lower mips pack more detail per texel, so their PSNR falls with size; they are on screen only when tiny

NORMAL_NAME = re.compile(r'(?:^|[_.\- ])(?:normal|nrm)(?:[_.\- ]|$)', re.I)
DATA_NAME = re.compile(r'(?:^|[_.\- ])(?:displacement|height\w*|rough\w*|metallic|orm|occlusion\w*|mask\w*|overlay\w*)', re.I)
DATA_DIR = re.compile(r'/\d+(?:mask|overlays)/', re.I)

# The bar. Colour and data maps: worst-channel PSNR and block SSIM against the lossless level; a cutout edge may not move.
# Normals: BC5 keeps X and Y and the engine rebuilds Z, so the source must already be a unit tangent-space map (src_ang_* is the angle
# the source loses to that rebuild alone), and the angle between the source normal and the one rebuilt from the decoded BC5 channels
# stays inside the budget: 1 degree mean and 8 degrees at the 99.9th percentile move a diffuse term by under 2 % and 14 %
# on the hard panel edges of a few texels.
LIMITS = {
    'color': dict(psnr=40.0, psnr_mip=36.0, ssim=0.990, cutout_flip=0.002),
    'data': dict(psnr=44.0, psnr_mip=40.0, ssim=0.995, cutout_flip=0.001),
    'normal': dict(src_ang_mean=0.1, src_ang_p999=1.5, ang_mean=1.0, ang_p999=8.0, ang_max=30.0, ang_mip_p999=8.0),
}


def encoder_path():
    return Path(os.environ.get('MC2_BCENC') or Path(__file__).resolve().parent / 'bcenc' / 'bcenc')


def cache_id():
    """What the cook bytes depend on besides the source: the policy, this file (limits, writer) and the encoder binary."""
    h = hashlib.sha256(POLICY.encode() + Path(__file__).read_bytes())
    enc = encoder_path()
    h.update(enc.read_bytes() if enc.is_file() else b'no-encoder')
    return h.hexdigest()[:32]


def eligible(rel):
    low = rel.lower().replace('\\', '/')
    if low.startswith('mods/'):
        low = low.split('/', 2)[2] if low.count('/') >= 2 else low
    return low.startswith(BC_ROOTS)


def classify(rel):
    """'normal' | 'data' | 'color' from the file name and folder."""
    low = rel.lower().replace('\\', '/')
    name = low.rsplit('/', 1)[-1]
    if NORMAL_NAME.search(name):
        return 'normal'
    if DATA_NAME.search(name) or DATA_DIR.search('/' + low.rsplit('/', 1)[0] + '/'):
        return 'data'
    return 'color'


def vk_for(role, srgb):
    return VK_BC5 if role == 'normal' else VK_BC7_SRGB if srgb else VK_BC7


# ---------------------------------------------------------------- encode / decode

def encode_levels(levels, role):
    """Block bytes per level (mip 0 first), encoded with the bcenc binary at its highest-quality settings."""
    enc = encoder_path()
    if not enc.is_file():
        raise RuntimeError(f'bcenc not found at {enc} (build it with tools/assets/bcenc/build.sh, or set MC2_BCENC)')
    with tempfile.TemporaryDirectory(prefix='bcenc-') as td:
        src, dst = Path(td, 'in.raw'), Path(td, 'out.bin')
        with open(src, 'wb') as f:
            f.write(b'BCE1' + struct.pack('<II', 5 if role == 'normal' else 7, len(levels)))
            for lv in levels:
                f.write(struct.pack('<II', lv.shape[1], lv.shape[0]) + np.ascontiguousarray(lv).tobytes())
        sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'scripts'))
        import console_child
        subprocess.run([str(enc), str(src), str(dst)], check=True, **console_child.child_kwargs(redirected=True))
        blob = dst.read_bytes()
    out, at = [], 0
    for lv in levels:
        n = ((lv.shape[1] + 3) // 4) * ((lv.shape[0] + 3) // 4) * 16
        out.append(blob[at:at + n])
        at += n
    if at != len(blob):
        raise RuntimeError('bcenc output size mismatch')
    return out


def decode_level(vk, w, h, raw):
    """RGBA8 of one BC level as a decoder presents it (BC5: R and G only, B = 0, A = 255)."""
    import io
    hdr = b'DDS ' + struct.pack('<7I', 124, 0x1007, h, w, 0, 0, 0) + b'\x00' * 44 + struct.pack('<2I4s5I', 32, 4, b'DX10', 0, 0, 0, 0, 0)
    hdr += struct.pack('<5I', 0x1000, 0, 0, 0, 0) + struct.pack('<5I', DXGI[vk], 3, 0, 1, 0)
    with Image.open(io.BytesIO(hdr + raw)) as im:
        im.load()
        a = np.asarray(im.convert('RGBA'), dtype=np.uint8).copy()
    if vk == VK_BC5:
        a[..., 2] = 0
        a[..., 3] = 255
    return a


# ---------------------------------------------------------------- measurement

def psnr(a, b):
    d = a.astype(np.float32) - b.astype(np.float32)
    mse = float((d * d).mean())
    return 99.0 if mse == 0 else float(10 * np.log10(255.0 * 255.0 / mse))


def block_ssim(a, b):
    """Mean SSIM of the luma over 8x8 tiles (a tile is two BC blocks across); one tile when the image is smaller."""
    def luma(x):
        return (x[..., 0] * 0.299 + x[..., 1] * 0.587 + x[..., 2] * 0.114).astype(np.float32)
    ya, yb = luma(a), luma(b)
    h, w = ya.shape
    t = 8 if min(h, w) >= 8 else min(h, w)
    h, w = h // t * t, w // t * t
    ta = ya[:h, :w].reshape(h // t, t, w // t, t).transpose(0, 2, 1, 3).reshape(-1, t * t)
    tb = yb[:h, :w].reshape(h // t, t, w // t, t).transpose(0, 2, 1, 3).reshape(-1, t * t)
    ma, mb = ta.mean(1), tb.mean(1)
    va, vb = ta.var(1), tb.var(1)
    cov = ((ta - ma[:, None]) * (tb - mb[:, None])).mean(1)
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    return float((((2 * ma * mb + c1) * (2 * cov + c2)) / ((ma * ma + mb * mb + c1) * (va + vb + c2))).mean())


def normal_vectors(rgba):
    n = rgba[..., :3].astype(np.float32) / 127.5 - 1.0
    ln = np.sqrt((n * n).sum(-1, keepdims=True))
    return n / np.maximum(ln, 1e-6)


def rebuilt_normals(rgba):
    xy = rgba[..., :2].astype(np.float32) / 127.5 - 1.0
    z = np.sqrt(np.maximum(0.0, 1.0 - (xy * xy).sum(-1, keepdims=True)))
    n = np.concatenate([xy, z], -1)
    return n / np.maximum(np.sqrt((n * n).sum(-1, keepdims=True)), 1e-6)


def angle_stats(src, dec):
    """Degrees between the source normal and the rebuilt one: mean, 99.9th percentile, max."""
    dot = np.clip((normal_vectors(src) * rebuilt_normals(dec)).sum(-1), -1.0, 1.0)
    deg = np.degrees(np.arccos(dot)).ravel()
    return float(deg.mean()), float(np.percentile(deg, 99.9)), float(deg.max())


def measure(levels, decoded, role):
    """Quality of the decoded chain against the lossless one."""
    s = {'role': role}
    if role == 'normal':
        m0, p0, x0 = angle_stats(levels[0], decoded[0])
        s.update(ang_mean=round(m0, 4), ang_p999=round(p0, 4), ang_max=round(x0, 3))
        fm, fp, _ = angle_stats(levels[0], levels[0])
        s.update(src_ang_mean=round(fm, 4), src_ang_p999=round(fp, 4))
        worst = 0.0
        for lv, dc in zip(levels[1:], decoded[1:]):
            if min(lv.shape[:2]) >= MIP_GATE_EDGE:
                worst = max(worst, angle_stats(lv, dc)[1])
        s['ang_mip_p999'] = round(worst, 4)
        return s
    rgb = [psnr(l[..., :3], d[..., :3]) for l, d in zip(levels, decoded)]
    alpha_varies = bool((levels[0][..., 3] != levels[0][0, 0, 3]).any())
    alp = [psnr(l[..., 3], d[..., 3]) for l, d in zip(levels, decoded)] if alpha_varies else [99.0]
    chan0 = min(psnr(levels[0][..., c], decoded[0][..., c]) for c in range(3 + alpha_varies))
    mips = [min(rgb[i], alp[i] if alpha_varies else 99.0) for i in range(1, len(levels)) if min(levels[i].shape[:2]) >= MIP_GATE_EDGE]
    flips = 0.0
    a0 = levels[0][..., 3]
    if alpha_varies and a0.min() < 128 <= a0.max():
        flips = float(((a0 >= 128) != (decoded[0][..., 3] >= 128)).mean())
    s.update(psnr_rgb=round(rgb[0], 2), psnr_alpha=round(alp[0], 2), psnr_chan_min=round(chan0, 2),
             psnr_mip_min=round(min(mips), 2) if mips else 99.0, ssim=round(block_ssim(levels[0], decoded[0]), 5),
             cutout_flip=round(flips, 5), alpha_varies=alpha_varies)
    return s


def judge(stats):
    """None when the cook meets the bar of its role, else the reason it does not."""
    role = stats['role']
    lim = LIMITS[role]
    if role == 'normal':
        bad = [f'{k} {stats[k]} > {lim[k]}' for k in ('src_ang_mean', 'src_ang_p999', 'ang_mean', 'ang_p999', 'ang_max') if stats[k] > lim[k]]
        if stats['ang_mip_p999'] > lim['ang_mip_p999']:
            bad.append(f"ang_mip_p999 {stats['ang_mip_p999']} > {lim['ang_mip_p999']}")
        return '; '.join(bad) or None
    bad = []
    if min(stats['psnr_chan_min'], stats['psnr_alpha']) < lim['psnr']:
        bad.append(f"mip0 channel psnr {min(stats['psnr_chan_min'], stats['psnr_alpha'])} < {lim['psnr']}")
    if stats['psnr_mip_min'] < lim['psnr_mip']:
        bad.append(f"mip psnr {stats['psnr_mip_min']} < {lim['psnr_mip']}")
    if stats['ssim'] < lim['ssim']:
        bad.append(f"ssim {stats['ssim']} < {lim['ssim']}")
    if stats['cutout_flip'] > lim['cutout_flip']:
        bad.append(f"cutout edge moved {stats['cutout_flip']} > {lim['cutout_flip']}")
    return '; '.join(bad) or None


# ---------------------------------------------------------------- KTX2 writer

def _dfd(vk):
    srgb = vk == VK_BC7_SRGB
    if vk == VK_BC5:
        model, samples = 132, [(0, 63, 0, 0, 0xFFFFFFFF), (64, 63, 1, 0, 0xFFFFFFFF)]
    else:
        model, samples = 134, [(0, 127, 0, 0, 0xFFFFFFFF)]
    block = struct.pack('<IHHBBBB4B8B', 0, 2, 24 + 16 * len(samples), model, 1, 2 if srgb else 1, 0, 3, 3, 0, 0, 16, 0, 0, 0, 0, 0, 0, 0)
    for off, length, ch, lower, upper in samples:
        block += struct.pack('<HBB4BII', off, length, ch, 0, 0, 0, 0, lower, upper)
    return struct.pack('<I', 4 + len(block)) + block


def kv_entry(key, value):
    kv = key.encode() + b'\0' + value
    return struct.pack('<I', len(kv)) + kv + b'\0' * (-len(kv) % 4)


def build_ktx2(vk, width, height, blocks, kvd=b''):
    """KTX2 of BC blocks, stored (supercompression none), mip 0 first in the index and smallest level first on disk."""
    n = len(blocks)
    dfd = _dfd(vk)
    dfd_off = 80 + 24 * n
    kvd_off = dfd_off + len(dfd)
    pos = (kvd_off + len(kvd) + 15) & ~15
    offs = {}
    for i in reversed(range(n)):
        pos = (pos + 15) & ~15
        offs[i] = pos
        pos += len(blocks[i])
    head = KTX2_MAGIC + struct.pack('<IIIIIIIII', vk, 1, width, height, 0, 0, 1, n, 0)
    head += struct.pack('<IIII', dfd_off, len(dfd), kvd_off, len(kvd)) + struct.pack('<QQ', 0, 0)
    index = b''.join(struct.pack('<QQQ', offs[i], len(blocks[i]), len(blocks[i])) for i in range(n))
    out = bytearray(head + index + dfd + kvd)
    for i in reversed(range(n)):
        out += b'\0' * (offs[i] - len(out))
        out += blocks[i]
    return bytes(out)


def recook_marker(role, vk):
    """KVD entry that tags a member as a recook output (the release gate accepts BC only with it)."""
    return kv_entry('MC2BC', f'{POLICY} {role} {vk}'.encode())


def is_recook(ktx2_head):
    """True when the first bytes of a KTX2 hold the recook marker."""
    return b'MC2BC\0' + POLICY.encode() in ktx2_head


# ---------------------------------------------------------------- the cook

def recook(levels, rel, srgb, kvd=b''):
    """levels: lossless RGBA8 chain (mip 0 first). Returns a dict: accepted, reason, stats, and ktx2 bytes when accepted."""
    if not eligible(rel):
        return {'accepted': False, 'reason': 'ui-or-system art: decoded to RGBA8 on the CPU at load, no upload or VRAM gain'}
    h, w = levels[0].shape[:2]
    if min(h, w) < MIN_EDGE:
        return {'accepted': False, 'reason': f'an edge under {MIN_EDGE} px: no disk gain, most exposed to 4x4 blocks'}
    role = classify(rel)
    if role == 'normal' and not rel.lower().replace('\\', '/').lstrip('/').startswith(BC5_NORMAL_ROOTS):
        return {'accepted': False, 'reason': 'normal map read by a loader that keeps RGBA8 (terrain layer arrays have no BC5 Z rebuild)'}
    vk = vk_for(role, srgb)
    blocks = encode_levels(levels, role)
    decoded = [decode_level(vk, lv.shape[1], lv.shape[0], b) for lv, b in zip(levels, blocks)]
    stats = measure(levels, decoded, role)
    bad = judge(stats)
    bc_bytes = sum(len(b) for b in blocks)
    stats.update(vk=vk, bytes_bc=bc_bytes, bytes_rgba=sum(lv.nbytes for lv in levels))
    if bad:
        return {'accepted': False, 'reason': bad, 'stats': stats}
    return {'accepted': True, 'reason': None, 'stats': stats, 'vk': vk,
            'ktx2': build_ktx2(vk, w, h, blocks, recook_marker(role, vk) + kvd)}
