"""Offline tree foliage cook: bark vs leaf split, chained capped bark simplification,
aggregate (nested-subset, area-preserving) leaf-card LOD, far proxy, coverage gates.

  py -3 tools/tree_foliage_cook.py <source_lod0.glb> <texture_dir> <out_dir> [--sheet]
  py -3 tools/tree_foliage_cook.py <source_lod0.glb> <texture_dir> <out_dir> --recook-lod0 [CAP_TRIS] [--sheet]
  py -3 tools/tree_foliage_cook.py <source_lod0.glb> <texture_dir> <out_dir> --mid-lod [SHARE] [--sheet]
  py -3 tools/tree_foliage_cook.py --tet-proxy <species_lod2.glb> <texture_dir> <out_dir> [--species NAME] [--proofs DIR] [--ncell N] [--no-fit]

LOD0 is the source file copied unchanged. Writes lod1..lod3 and far next to it, a
<stem>.report.json and (with --sheet) a contact sheet. Exits 1 if any gate misses.
Textures are external TGA files named by the glb image uris (texture_dir).
"""
import copy
import ctypes
import json
import shutil
import struct
import sys
from pathlib import Path

import numpy as np
import scipy.sparse as sp
from PIL import Image
from scipy.sparse.csgraph import connected_components

from tree_glb import read_glb, write_glb, accessor

LEVELS = ('lod0', 'lod1', 'lod2', 'lod3', 'far')
# per-level bark: tri ratio vs source mesh, absolute error cap as a fraction of the tree bbox diagonal
BARK_RATIO = (1.0, .15, .05, .012)
BARK_ERR = (0., .004, .012, .03, .10)
BARK_FAR_TRIS = 300
LEAF_FRAC = (1.0, 1.0, .35)       # lod1 = hulls of every card, lod2 = 35% of cards
LEAF_LOD3_SHARE = .008            # lod3 leaf tris as a share of LOD0 total tris
LEAF_FAR_TRIS = 1200
GATE_LOD3 = .015
GATE_FAR = 2000
GATE_BYTES = 1.3
# recook mode (PT-5): LOD0 = nested subset of the leaflet hull cards, area-preserving (fewer, larger alpha cards)
RECOOK_CAP_TRIS = 400_000
RECOOK_BARK_SHARE = .4            # share of the cap spent on bark at LOD0 (source bark is ~1.46 M tris)
RECOOK_LOD1_BARK = .6             # LOD1 bark tris as a share of the recooked LOD0 bark (chained)
RECOOK_LOD1_SHARE = .8            # LOD1 keeps this share of the recooked LOD0 cards (nested prefix)
MID_SHARE = .25                   # mid LOD (PERF-TREES S3): total tris as a share of the source LOD0
MID_BARK_SHARE = .4               # share of the mid budget spent on bark
MID_GATE_COVERAGE = .11           # low-pass alpha density error vs the source LOD0
RECOOK_GATE_COVERAGE = (.11, .14)  # lod0, lod1 low-pass alpha density error vs the original LOD0
# low-pass (8x8 px blocks of a 256 px view) alpha density error vs LOD0, mean over 9 views, per level
GATE_COVERAGE = (0., .10, .20, .30, .45)
FLOAT_ATTRS = ('POSITION', 'NORMAL', 'TEXCOORD_0', 'TEXCOORD_1', 'COLOR_0')


# --------------------------------------------------------------------------- model
def load(path, texdir, placeholder_missing=False):
    """-> dict(doc, meshes=[dict(node, cls, attrs, idx, tex)], tex={index: rgba array}).
    placeholder_missing: a texture file that is not on disk becomes an opaque white 4x4 (callers that
    only move geometry); otherwise a missing texture raises."""
    doc, bin_ = read_glb(path)
    for n in doc['nodes']:
        assert not ({'matrix', 'translation', 'rotation', 'scale'} & set(n)), 'node transforms not supported'
    meshes, texcache = [], {}
    for ni, node in enumerate(doc['nodes']):
        if 'mesh' not in node:
            continue
        prim = doc['meshes'][node['mesh']]['primitives']
        assert len(prim) == 1 and prim[0].get('mode', 4) == 4
        p = prim[0]
        mat = doc['materials'][p['material']]
        attrs = {}
        for k, a in p['attributes'].items():
            arr = accessor(doc, bin_, a)
            if arr.dtype == np.uint8:
                arr = arr.astype(np.float32) / 255
            attrs[k] = arr.astype(np.float32)
        tex = mat['pbrMetallicRoughness']['baseColorTexture']['index']
        if tex not in texcache:
            uri = doc['images'][doc['textures'][tex]['source']]['uri']
            tp = Path(texdir) / uri
            if placeholder_missing and not tp.exists():
                texcache[tex] = np.full((4, 4, 4), 255, np.uint8)
            else:
                texcache[tex] = np.asarray(Image.open(tp).convert('RGBA'))
        meshes.append(dict(node=ni, cls='leaf' if mat.get('alphaMode') in ('MASK', 'BLEND') else 'bark',
                           attrs=attrs, idx=accessor(doc, bin_, p['indices']).ravel().astype(np.uint32), tex=tex))
    return dict(doc=doc, meshes=meshes, tex=texcache)


def geometry_bytes(meshes):
    return sum(len(m['attrs']['POSITION']) * sum(a.shape[1] for a in m['attrs'].values()) * 4 + len(m['idx']) * 4 for m in meshes)


def tris(meshes, cls=None):
    return sum(len(m['idx']) // 3 for m in meshes if cls in (None, m['cls']))


def components(idx, n):
    t = idx.reshape(-1, 3)
    a = sp.coo_matrix((np.ones(len(t) * 2), (np.r_[t[:, 0], t[:, 1]], np.r_[t[:, 1], t[:, 2]])), shape=(n, n))
    return connected_components(a, directed=False)[1]


def border_fraction(idx, n):
    t = idx.reshape(-1, 3)
    e = np.sort(np.r_[t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]], axis=1)
    key = e[:, 0].astype(np.int64) * n + e[:, 1]
    u, c = np.unique(key, return_counts=True)
    bv = np.unique(np.r_[u[c == 1] // n, u[c == 1] % n])
    used = len(np.unique(idx))
    return len(bv) / max(used, 1)


def component_report(model):
    out = []
    for m in model['meshes']:
        n = len(m['attrs']['POSITION'])
        lab = components(m['idx'], n)
        cnt = np.bincount(lab[m['idx'].reshape(-1, 3)[:, 0]])
        cnt = cnt[cnt > 0]
        out.append(dict(node=m['node'], cls=m['cls'], tris=len(m['idx']) // 3, cards=int(len(cnt)),
                        tris_per_card=dict(min=int(cnt.min()), median=float(np.median(cnt)), max=int(cnt.max())),
                        border_vertex_fraction=round(border_fraction(m['idx'], n), 4)))
    return out


# --------------------------------------------------------------------------- bark
def _lib():
    from meshoptimizer import _loader
    lib = _loader.lib
    p, n = ctypes.c_void_p, ctypes.c_size_t
    f = lib.meshopt_simplifyWithAttributes
    f.argtypes = [p, p, n, p, n, n, p, n, p, n, p, n, ctypes.c_float, ctypes.c_uint, p]
    f.restype = n
    return lib


def simplify_bark(attrs, idx, target_tris, abs_err, with_attrs=True, sloppy_ok=False):
    """No border lock, Prune on, absolute error cap. Returns index array (never empty).
    with_attrs=False (lod3/far) collapses on position only: UV/normal seams otherwise stall disjoint twigs."""
    lib = _lib()
    pos = np.ascontiguousarray(attrs['POSITION'])
    sec = np.ascontiguousarray(np.concatenate([attrs['NORMAL'], attrs.get('TEXCOORD_0', np.zeros((len(pos), 0), np.float32))], axis=1))
    w = np.array([.5] * 3 + [1.] * (sec.shape[1] - 3), np.float32)
    if not with_attrs:
        sec, w = np.zeros((len(pos), 1), np.float32), np.zeros(1, np.float32)
    out, err = np.empty_like(idx), ctypes.c_float(0)
    c = lib.meshopt_simplifyWithAttributes(out.ctypes.data, idx.ctypes.data, len(idx), pos.ctypes.data, len(pos), 12,
                                           sec.ctypes.data, sec.shape[1] * 4, w.ctypes.data, len(w), None,
                                           max(3, target_tris) * 3, abs_err, 8 | 4, ctypes.byref(err))
    if c < 6:  # pruned away entirely: keep the biggest surviving shape of the previous level instead
        c = lib.meshopt_simplifyWithAttributes(out.ctypes.data, idx.ctypes.data, len(idx), pos.ctypes.data, len(pos), 12,
                                               sec.ctypes.data, sec.shape[1] * 4, w.ctypes.data, len(w), None,
                                               6, abs_err, 4, ctypes.byref(err))
    if c < 6:
        return idx[:6].copy(), False
    if sloppy_ok and c // 3 > 1.5 * target_tris:
        # topology-preserving collapse stalled (non-manifold/duplicated shells): vertex-cluster instead
        import meshoptimizer as mo
        ext = float(np.ptp(pos, axis=0).max())
        out2 = np.empty_like(idx)
        n2 = mo.simplify_sloppy(out2, idx, pos, target_index_count=max(3, target_tris) * 3, target_error=min(1., abs_err / ext))
        if n2 >= 6:
            return out2[:n2].copy(), True
    return out[:c].copy(), False


def dedupe_tris(pos, idx, uv=None):
    """Drop coincident triangles (same welded vertex triple, either winding). Some source bark
    carries every face twice (4 faces per edge), which meshopt classes non-manifold and locks.
    With uv, vertices weld on position and uv, so a kept copy shades exactly like the dropped one."""
    key = np.round(pos, 4) if uv is None else np.hstack([np.round(pos, 4), np.round(uv, 4)])
    _, inv = np.unique(key, axis=0, return_inverse=True)
    t = np.sort(inv.ravel()[idx.reshape(-1, 3)], axis=1)
    _, first = np.unique(t, axis=0, return_index=True)
    return idx.reshape(-1, 3)[np.sort(first)].ravel().copy()


def dedupe_exact_tris(attrs, idx, eps=1e-4):
    """Drop true duplicate triangles only: the same corners in the same winding (any cyclic rotation)
    with equal position, normal, uv and every other float attribute within eps. A back-to-back face
    (same positions, reversed winding or different normals) is a distinct surface and stays."""
    cols = [np.asarray(attrs[k], np.float64).reshape(len(attrs['POSITION']), -1) for k in FLOAT_ATTRS if k in attrs]
    key = np.round(np.hstack(cols) / eps).astype(np.int64)
    _, vid = np.unique(key, axis=0, return_inverse=True)
    t = vid.ravel()[idx.reshape(-1, 3)]
    r = np.argmin(t, axis=1)                                    # rotate the smallest corner id first; winding survives
    rows = np.arange(len(t))[:, None]
    t = t[rows, (r[:, None] + np.arange(3)) % 3]
    _, first = np.unique(t, axis=0, return_index=True)
    return idx.reshape(-1, 3)[np.sort(first)].ravel().copy()


def dedup_lod0(source, texdir, out, log=print):
    """Write LOD0 with true duplicate triangles removed (PERF-TREES S6 r4). A repeated face (same
    winding, position, normal, uv) rasterizes the same pixels with the same shading, so the output is
    pixel-identical. The written file is read back so the report describes it.
    -> dict(per-primitive before/after tris, model=the written LOD0)"""
    m0 = load(source, texdir, placeholder_missing=True)
    rows, meshes = [], []
    for m in m0['meshes']:
        idx = dedupe_exact_tris(m['attrs'], m['idx'])
        rows.append(dict(node=m['node'], cls=m['cls'], before=len(m['idx']) // 3, after=len(idx) // 3))
        meshes.append(dict(m, idx=idx))
    write_level(m0, meshes, Path(out))
    written = load(out, texdir, placeholder_missing=True)
    rep = dict(source=str(source), prims=rows, before=sum(r['before'] for r in rows),
               after=tris(written['meshes']), model=written)
    assert rep['after'] == sum(r['after'] for r in rows)
    log(f"dedup lod0 {Path(source).name}: {rep['before']} -> {rep['after']} tris")
    return rep


def drop_degenerate(attrs, idx):
    """Drop zero-area triangles (repeated index, repeated position, or collinear corners). They
    rasterize no pixel, so the file is lossless to the eye; the survivors keep their order."""
    t = idx.reshape(-1, 3)
    p = attrs['POSITION'].astype(np.float64)
    a, b, c = p[t[:, 0]], p[t[:, 1]], p[t[:, 2]]
    cr = np.cross(b - a, c - a)
    keep = (cr * cr).sum(1) > 0
    keep &= (t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 0] != t[:, 2])
    return t[keep].ravel().copy()


def compact(attrs, idx):
    used, inv = np.unique(idx, return_inverse=True)
    return {k: v[used] for k, v in attrs.items()}, inv.astype(np.uint32)


# --------------------------------------------------------------------------- leaf cards
def card_hulls(m, tex):
    """Collapse each leaf component to its oriented hull rectangle (2 tris) with fitted UVs.
    Returns per-card arrays and visible alpha area (priority weight)."""
    a = m['attrs']
    pos = a['POSITION'].astype(np.float64)
    idx = m['idx'].reshape(-1, 3)
    lab = components(m['idx'], len(pos))
    used = np.zeros(len(pos), bool)
    used[m['idx']] = True
    ids = np.unique(lab[used])
    remap = np.zeros(lab.max() + 1, np.int64)
    remap[ids] = np.arange(len(ids))
    nc = len(ids)
    vl = remap[lab[used]]
    P = pos[used]

    def msum(v):
        return np.stack([np.bincount(vl, v[:, j], nc) for j in range(v.shape[1])], 1)
    cnt = np.bincount(vl, minlength=nc).astype(np.float64)
    mean = msum(P) / cnt[:, None]
    D = P - mean[vl]
    cov = np.stack([np.stack([np.bincount(vl, D[:, i] * D[:, j], nc) for j in range(3)], 1) for i in range(3)], 1) / cnt[:, None, None]
    w_, v_ = np.linalg.eigh(cov)
    e1, e2, en = v_[:, :, 2], v_[:, :, 1], v_[:, :, 0]
    nrm = msum(a['NORMAL'][used].astype(np.float64))
    nrm /= np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-12)
    en = en * np.where((en * nrm).sum(1) < 0, -1, 1)[:, None]
    # PCA axes have arbitrary handedness; front faces must agree with the authored normal.
    e2 = e2 * np.where((np.cross(e1, e2) * en).sum(1) < 0, -1, 1)[:, None]
    A, B = (D * e1[vl]).sum(1), (D * e2[vl]).sum(1)
    order = np.argsort(vl, kind='stable')
    starts = np.r_[0, np.cumsum(cnt.astype(np.int64))[:-1]]
    amin, amax = (f.reduceat(A[order], starts) for f in (np.minimum, np.maximum))
    bmin, bmax = (f.reduceat(B[order], starts) for f in (np.minimum, np.maximum))
    ca, cb = np.stack([amin, amax, amax, amin], 1), np.stack([bmin, bmin, bmax, bmax], 1)
    corners = mean[:, None, :] + ca[:, :, None] * e1[:, None, :] + cb[:, :, None] * e2[:, None, :]
    # affine UV fit per card: uv = c + a*Ua + b*Ub (normal equations)
    X = np.stack([np.ones_like(A), A, B], 1)
    XtX = np.stack([np.stack([np.bincount(vl, X[:, i] * X[:, j], nc) for j in range(3)], 1) for i in range(3)], 1) + np.eye(3) * 1e-12
    cards = dict(corners=corners, normal=en, nc=nc)
    uvres = 0.
    for key in ('TEXCOORD_0', 'TEXCOORD_1'):
        if key not in a:
            continue
        uv = a[key][used].astype(np.float64)
        coef = np.linalg.solve(XtX, np.stack([msum(X * uv[:, [j]]) for j in range(2)], 2))  # (nc,3,2)
        fit = np.einsum('vi,vij->vj', X, coef[vl])
        uvres = max(uvres, float(np.abs(fit - uv).max())) if key == 'TEXCOORD_0' else uvres
        Xc = np.stack([np.ones_like(ca), ca, cb], 2)
        cards[key] = np.einsum('nki,nij->nkj', Xc, coef)
    if 'COLOR_0' in a:
        cards['COLOR_0'] = msum(a['COLOR_0'][used].astype(np.float64)) / cnt[:, None]
    cards['uv_fit_max_residual'] = uvres
    # visible alpha area: hull area x opaque fraction of its UV window (8x8 nearest samples)
    uvc = cards['TEXCOORD_0']
    lo, hi = uvc.min(1), uvc.max(1)
    g = (np.arange(8) + .5) / 8
    s = lo[:, None, None, :] + (hi - lo)[:, None, None, :] * np.stack(np.meshgrid(g, g), -1)[None]
    frac = alpha_at(tex, s.reshape(nc, 64, 2)).mean(1)
    area = (amax - amin) * (bmax - bmin)
    cards['weight'] = np.maximum(area * frac, 1e-9)
    cards['centroid'] = corners.mean(1)
    return cards


def alpha_at(tex, uv, cutoff=.5):
    h, w = tex.shape[:2]
    x = np.floor((uv[..., 0] % 1.) * w).astype(int).clip(0, w - 1)
    y = np.floor((uv[..., 1] % 1.) * h).astype(int).clip(0, h - 1)
    return tex[y, x, 3] >= cutoff * 255


def leaf_level(m, cards, order, frac_cards=None, n_keep=None):
    """Nested subset: first n_keep cards of `order`; survivors scaled about their centroid by
    sqrt(total visible area / kept visible area). Returns attrs, idx."""
    k = max(1, min(cards['nc'], n_keep if n_keep is not None else int(round(cards['nc'] * frac_cards))))
    sel = order[:k]
    s = np.sqrt(cards['weight'].sum() / cards['weight'][sel].sum()) if k < cards['nc'] else 1.
    c = cards['centroid'][sel][:, None, :]
    pos = (c + s * (cards['corners'][sel] - c)).reshape(-1, 3)
    attrs = {'POSITION': pos.astype(np.float32), 'NORMAL': np.repeat(cards['normal'][sel], 4, axis=0).astype(np.float32)}
    for key in ('TEXCOORD_0', 'TEXCOORD_1'):
        if key in cards:
            attrs[key] = cards[key][sel].reshape(-1, 2).astype(np.float32)
    if 'COLOR_0' in cards:
        attrs['COLOR_0'] = np.repeat(cards['COLOR_0'][sel], 4, axis=0).astype(np.float32)
    attrs = {k_: attrs[k_] for k_ in m['attrs']}
    base = np.arange(k, dtype=np.uint32)[:, None] * 4
    idx = (base + np.array([0, 1, 2, 0, 2, 3], np.uint32)).ravel()
    return attrs, idx, float(s)


# --------------------------------------------------------------------------- raster (ortho)
def view_basis(az, el):
    az, el = np.radians(az), np.radians(el)
    d = np.array([np.cos(el) * np.sin(az), -np.sin(el), np.cos(el) * np.cos(az)])   # towards camera; source trees grow toward -Y
    up = np.array([0, -1, 0.]) if abs(np.sin(el)) < .99 else np.array([0, 0, -1.])
    r = np.cross(up, d)
    r /= np.linalg.norm(r)
    return r, np.cross(d, r), d


def rasterize(model, az, el, window, res, color=False, light=None, visible=None):
    """Orthographic raster of every mesh. coverage (res,res) bool of opaque-after-alpha-test
    fragments; with color=True a depth-tested rgb image instead."""
    r, u, d = view_basis(az, el)
    cx, cy, half = window
    cov = np.zeros((res, res), bool)
    zb = np.full((res, res), np.inf)
    img = np.zeros((res, res, 3), np.float32)
    ids = np.full((res, res), -1, np.int64) if visible is not None else None
    for mi, m in enumerate(model['meshes']):
        P = m['attrs']['POSITION']
        t = m['idx'].reshape(-1, 3)
        sx = (P @ r - cx) / half * .5 * res + res / 2
        sy = res / 2 - (P @ u - cy) / half * .5 * res
        z = P @ d
        tx, ty, tz = sx[t], sy[t], z[t]
        uv = m['attrs']['TEXCOORD_0'][t]
        tex = model['tex'][m['tex']]
        nrm = m['attrs']['NORMAL'][t].mean(1)
        shade = .4 + .6 * np.abs(nrm @ (light if light is not None else d)) if color else None
        x0, x1 = np.floor(tx.min(1)).astype(int).clip(0, res - 1), np.ceil(tx.max(1)).astype(int).clip(0, res - 1)
        y0, y1 = np.floor(ty.min(1)).astype(int).clip(0, res - 1), np.ceil(ty.max(1)).astype(int).clip(0, res - 1)
        vis = (tx.max(1) >= 0) & (tx.min(1) <= res) & (ty.max(1) >= 0) & (ty.min(1) <= res)
        size = np.maximum(x1 - x0, y1 - y0) + 1
        bucket = np.ceil(np.log2(size)).astype(int)
        for b in np.unique(bucket[vis]):
            sel = np.nonzero(vis & (bucket == b))[0]
            B = 1 << b
            step = max(1, 2_000_000 // (B * B))
            og = np.stack(np.meshgrid(np.arange(B), np.arange(B)), -1).reshape(-1, 2)
            for s0 in range(0, len(sel), step):
                ii = sel[s0:s0 + step]
                px = x0[ii][:, None] + og[None, :, 0]
                py = y0[ii][:, None] + og[None, :, 1]
                fx, fy = px + .5, py + .5
                ax, ay, bx, by, cx_, cy_ = (tx[ii, 0, None], ty[ii, 0, None], tx[ii, 1, None], ty[ii, 1, None], tx[ii, 2, None], ty[ii, 2, None])
                den = (by - cy_) * (ax - cx_) + (cx_ - bx) * (ay - cy_)
                den = np.where(np.abs(den) < 1e-12, 1e-12, den)
                w0 = ((by - cy_) * (fx - cx_) + (cx_ - bx) * (fy - cy_)) / den
                w1 = ((cy_ - ay) * (fx - cx_) + (ax - cx_) * (fy - cy_)) / den
                w2 = 1 - w0 - w1
                ok = (w0 >= 0) & (w1 >= 0) & (w2 >= 0) & (px <= x1[ii][:, None]) & (py <= y1[ii][:, None])
                # sub-pixel triangles: sample the centroid pixel so thin LOD0 geometry still counts
                none = ~ok.any(1)
                if none.any():
                    cxp = np.clip(np.floor((ax + bx + cx_)[none, 0] / 3), 0, res - 1)
                    cyp = np.clip(np.floor((ay + by + cy_)[none, 0] / 3), 0, res - 1)
                    px[none, 0], py[none, 0] = cxp, cyp
                    w0[none, 0] = w1[none, 0] = w2[none, 0] = 1 / 3
                    ok[none, 0] = True
                ti, ci = np.nonzero(ok)
                if not len(ti):
                    continue
                g = ii[ti]
                W = np.stack([w0[ti, ci], w1[ti, ci], w2[ti, ci]], 1)
                fuv = np.einsum('fk,fkj->fj', W, uv[g])
                al = alpha_at(tex, fuv) if m['cls'] == 'leaf' else np.ones(len(g), bool)
                X, Y = px[ti, ci][al], py[ti, ci][al]
                if not color and visible is None:
                    cov[Y, X] = True
                    continue
                zf = np.einsum('fk,fk->f', W, tz[g])[al]
                gi = g[al]
                keep = np.argsort(zf, kind='stable')  # far first; ties consistently retain the last card
                X, Y, zf, gi = X[keep], Y[keep], zf[keep], gi[keep]
                fu = fuv[al][keep]
                ph = (-zf) < zb[Y, X]
                X, Y, zf, gi, fu = X[ph], Y[ph], zf[ph], gi[ph], fu[ph]
                if visible is not None:
                    ids[Y, X] = (np.int64(mi) << 32) | (gi // 2) if m['cls'] == 'leaf' else -1
                    zb[Y, X] = -zf
                    continue
                h, w = tex.shape[:2]
                rgb = tex[(fu[:, 1] % 1 * h).astype(int).clip(0, h - 1), (fu[:, 0] % 1 * w).astype(int).clip(0, w - 1), :3] / 255.
                img[Y, X] = rgb * shade[gi][:, None]
                zb[Y, X] = -zf
    if visible is not None:
        winners = np.unique(ids[ids >= 0])
        for mi, keep in enumerate(visible):
            keep[(winners[winners >> 32 == mi] & 0xffffffff).astype(np.int64)] = True
    return img if color else cov


VIEWS = [(k * 45., 10. if k % 2 == 0 else 45.) for k in range(8)] + [(0., 90.)]


def prune_unseen_cards(model, res=256):
    """Keep LOD2 cards visible in any cook view, without enlarging or moving survivors.

    This is a sampled visibility approximation; the in-engine look comparison remains required.
    The old area-weighted subset spends hundreds of thousands of cards inside the crown.
    """
    visible = [np.zeros(len(m['idx']) // 6, bool) if m['cls'] == 'leaf' else np.zeros(0, bool)
               for m in model['meshes']]
    c, h = window_of(model)
    for az, el in VIEWS:
        rasterize(model, az, el, view_window(c, h, az, el), res, visible=visible)
    meshes = []
    for m, keep in zip(model['meshes'], visible):
        if m['cls'] == 'leaf':
            if not keep.any():
                keep[0] = True  # retain the authored shape node even if wholly occluded
            attrs, idx = compact(m['attrs'], m['idx'].reshape(-1, 6)[keep].ravel())
            m = dict(m, attrs=attrs, idx=idx)
        meshes.append(m)
    return dict(model, meshes=meshes)


def window_of(model):
    P = np.concatenate([m['attrs']['POSITION'] for m in model['meshes']])
    c, h = (P.min(0) + P.max(0)) / 2, np.linalg.norm(P.max(0) - P.min(0)) / 2 * 1.03
    return c, h


def cap_crown_coverage(model, nearer, res=256):
    """Bound enlarged coarse cards by the nearer crown, retaining the card budget."""
    c, h = window_of(nearer)
    windows = [view_window(c, h, az, el) for az, el in VIEWS]
    limits = [rasterize(nearer, az, el, win, res).sum()
              for (az, el), win in zip(VIEWS, windows)]
    leaves = [m for m in model['meshes'] if m['cls'] == 'leaf']
    original = [m['attrs']['POSITION'].reshape(-1, 4, 3).copy() for m in leaves]
    centers = [p.mean(1, keepdims=True) for p in original]
    scale = 1.
    for _ in range(32):
        coverage = [rasterize(model, az, el, win, res).sum()
                    for (az, el), win in zip(VIEWS, windows)]
        if all(a <= b for a, b in zip(coverage, limits)):
            return scale
        scale *= .96
        for m, p, center in zip(leaves, original, centers):
            m['attrs']['POSITION'] = (center + scale * (p - center)).reshape(-1, 3)
    raise ValueError('coarse crown still exceeds nearer coverage')


def view_window(c, h, az, el):
    r, u, _ = view_basis(az, el)
    return float(c @ r), float(c @ u), float(h)


def lowpass(cov, block=8):
    n = cov.shape[0] // block
    return cov[:n * block, :n * block].reshape(n, block, n, block).mean((1, 3))


def coverage_error(model0, model, res=256, cache={}):
    c, h = window_of(model0)
    errs = []
    for k, (az, el) in enumerate(VIEWS):
        win = view_window(c, h, az, el)
        key = (id(model0), k)
        if key not in cache:
            cache[key] = lowpass(rasterize(model0, az, el, win, res))
        d0, d1 = cache[key], lowpass(rasterize(model, az, el, win, res))
        errs.append(float(np.abs(d1 - d0).sum() / max(d0.sum(), 1e-9)))
    return dict(mean=float(np.mean(errs)), max=float(np.max(errs)), per_view=[round(e, 4) for e in errs])


# --------------------------------------------------------------------------- write
def write_level(src_model, meshes, path):
    doc = copy.deepcopy(src_model['doc'])
    doc['accessors'], doc['bufferViews'], data = [], [], bytearray()

    def view(raw, target=None):
        data.extend(b'\0' * (-len(data) % 4))
        bv = dict(buffer=0, byteOffset=len(data), byteLength=len(raw))
        if target:
            bv['target'] = target
        doc['bufferViews'].append(bv)
        data.extend(raw)
        return len(doc['bufferViews']) - 1
    by_node = {m['node']: m for m in meshes}
    for ni, node in enumerate(src_model['doc']['nodes']):
        if 'mesh' not in node:
            continue
        m = by_node[ni]
        if m['cls'] != 'leaf':
            m = dict(m, idx=drop_degenerate(m['attrs'], m['idx']))
        prim = doc['meshes'][node['mesh']]['primitives'][0]
        for key, arr in m['attrs'].items():
            arr = np.ascontiguousarray(arr, np.float32)
            acc = dict(bufferView=view(arr.tobytes(), 34962), componentType=5126, count=len(arr), type={1: 'SCALAR', 2: 'VEC2', 3: 'VEC3', 4: 'VEC4'}[arr.shape[1]])
            if key == 'POSITION':
                acc.update(min=arr.min(0).tolist(), max=arr.max(0).tolist())
            doc['accessors'].append(acc)
            prim['attributes'][key] = len(doc['accessors']) - 1
        doc['accessors'].append(dict(bufferView=view(m['idx'].astype('<u4').tobytes(), 34963), componentType=5125, count=len(m['idx']), type='SCALAR'))
        prim['indices'] = len(doc['accessors']) - 1
    write_glb(path, doc, data)


# --------------------------------------------------------------------------- cook
def cook(source, texdir, outdir, sheet=False, log=print):
    source, outdir = Path(source), Path(outdir)
    outdir.mkdir(parents=True, exist_ok=True)
    stem = source.name.replace('lod0', '{}')
    m0 = load(source, texdir)
    base = m0['meshes']
    report = dict(source=str(source), components=component_report(m0), levels={}, gates={})
    c, h = window_of(m0)
    diag = 2 * h / 1.03
    t0 = tris(base)
    leaves = [i for i, m in enumerate(base) if m['cls'] == 'leaf']
    barks = [i for i, m in enumerate(base) if m['cls'] == 'bark']
    cards = {i: card_hulls(base[i], m0['tex'][base[i]['tex']]) for i in leaves}
    rng = np.random.default_rng(1114)
    # Area already determines survivor size; weighting selection by it again biases crown colour.
    order = {i: rng.permutation(cards[i]['nc']) for i in leaves}
    ncards = sum(cards[i]['nc'] for i in leaves)
    bark0 = tris(base, 'bark')
    lvl = {0: base}
    # leaf plan: cards kept per level as a global fraction (nested: same order prefix)
    f3 = min(1., LEAF_LOD3_SHARE * t0 / 2 / ncards)
    ffar = min(1., LEAF_FAR_TRIS / 2 / ncards)
    fracs = (1., LEAF_FRAC[1], LEAF_FRAC[2], f3, ffar)
    prev = {i: dedupe_tris(base[i]['attrs']['POSITION'], base[i]['idx']) for i in barks}
    report['bark_duplicate_tri_fraction'] = {i: 1 - len(prev[i]) / len(base[i]['idx']) for i in barks}
    for L in range(1, 5):
        out = []
        for i, m in enumerate(base):
            if m['cls'] == 'leaf':
                attrs, idx, scale = leaf_level(m, cards[i], order[i], fracs[L])
                out.append(dict(m, attrs=attrs, idx=idx, scale=scale))
            else:
                tgt = max(4, int(len(m['idx']) // 3 * BARK_RATIO[L])) if L < 4 else max(4, int(BARK_FAR_TRIS * len(m['idx']) / 3 / bark0))
                err = BARK_ERR[L]
                idx, slp = simplify_bark(m['attrs'], prev[i], tgt, err * diag, L <= 2, L >= 2)
                while L == 4 and len(idx) // 3 > 1.5 * tgt and err < .4:   # far tier: relax the cap until near target
                    err *= 1.5
                    idx, slp = simplify_bark(m['attrs'], prev[i], tgt, err * diag, L <= 2, L >= 2)
                m = dict(m, far_err=err if L == 4 else 0, sloppy=slp)
                prev[i] = idx
                attrs, cidx = compact(m['attrs'], idx)
                out.append(dict(m, attrs=attrs, idx=cidx))
        lvl[L] = out
    # write + read back (the gates measure the files, not the in-memory arrays)
    models = {0: m0}
    models[0] = dedup_lod0(source, texdir, outdir / stem.format('lod0'), log=log)['model']
    for L in range(1, 5):
        p = outdir / stem.format(LEVELS[L])
        if L >= 3:
            for i in leaves:
                keep = len(models[L - 1]['meshes'][i]['idx']) // 6
                if len(lvl[L][i]['idx']) // 6 > keep:
                    if keep:
                        attrs, idx, scale = leaf_level(base[i], cards[i], order[i], n_keep=keep)
                        lvl[L][i] = dict(lvl[L][i], attrs=attrs, idx=idx, scale=scale)
                    else:
                        lvl[L][i] = dict(lvl[L][i], attrs={k: v[:0] for k, v in base[i]['attrs'].items()}, idx=base[i]['idx'][:0])
        write_level(m0, lvl[L], p)
        models[L] = load(p, texdir)
        if L == 2:
            pruned = prune_unseen_cards(models[L])
            write_level(m0, pruned['meshes'], p)
            models[L] = load(p, texdir)
        if L >= 3:
            cap_crown_coverage(models[L], models[L - 1])
            write_level(m0, models[L]['meshes'], p)
            models[L] = load(p, texdir)
    nodes0 = sum('mesh' in n for n in m0['doc']['nodes'])
    b0 = geometry_bytes(models[0]['meshes'])
    fails = []
    prevt = None
    for L in range(5):
        ms = models[L]['meshes']
        row = dict(level=LEVELS[L], tris=tris(ms), bark_tris=tris(ms, 'bark'), leaf_tris=tris(ms, 'leaf'),
                   geometry_bytes=geometry_bytes(ms), file_bytes=(outdir / stem.format(LEVELS[L])).stat().st_size,
                   shape_nodes=len(ms), per_node_tris=[len(m['idx']) // 3 for m in ms])
        row['coverage_error'] = coverage_error(m0, models[L]) if L else dict(mean=0., max=0., per_view=[])
        if L and row['coverage_error']['mean'] > GATE_COVERAGE[L]:
            fails.append(f'coverage {LEVELS[L]} {row["coverage_error"]["mean"]:.3f} > {GATE_COVERAGE[L]}')
        if row['shape_nodes'] != nodes0:
            fails.append(f'shape nodes {LEVELS[L]} {row["shape_nodes"]} != {nodes0}')
        if prevt is not None:
            if row['tris'] >= prevt['tris']:
                fails.append(f'chain not monotonic at {LEVELS[L]}')
            if any(a > b for a, b in zip(row['per_node_tris'], prevt['per_node_tris'])) and L > 1:
                fails.append(f'per-node tris grow at {LEVELS[L]}')
        prevt = row
        report['levels'][LEVELS[L]] = row
        log(json.dumps({k: v for k, v in row.items() if k != 'per_node_tris'}))
    lv = report['levels']
    if lv['lod3']['tris'] > GATE_LOD3 * t0:
        fails.append(f'lod3 {lv["lod3"]["tris"]} > {GATE_LOD3 * t0:.0f}')
    if lv['far']['tris'] > GATE_FAR:
        fails.append(f'far {lv["far"]["tris"]} > {GATE_FAR}')
    total = sum(lv[k]['geometry_bytes'] for k in LEVELS)
    report['bytes'] = dict(lod0=b0, all_levels=total, ratio=total / b0)
    if total > GATE_BYTES * b0:
        fails.append(f'bytes {total / b0:.3f}x > {GATE_BYTES}')
    report['leaf_scales'] = {LEVELS[L]: [round(m['scale'], 2) for m in lvl[L] if 'scale' in m] for L in range(1, 5)}
    report['sloppy_bark_nodes'] = {LEVELS[L]: [m['node'] for m in lvl[L] if m.get('sloppy')] for L in range(1, 5)}
    report['far_bark_err_cap_frac_of_diag'] = max((m.get('far_err', 0) for m in lvl[4]), default=0)
    report['uv_fit_max_residual'] = max(cards[i]['uv_fit_max_residual'] for i in leaves)
    report['gates'] = dict(failed=fails, passed=not fails, coverage_bound=GATE_COVERAGE)
    (outdir / (stem.format('report').replace('.glb', '.json'))).write_text(json.dumps(report, indent=1))
    if sheet:
        contact_sheet(models, outdir / stem.format('sheet').replace('.glb', '.png'))
    return report


def recook_lod0(source, texdir, outdir, cap=RECOOK_CAP_TRIS, sheet=False, log=print):
    """Re-cook LOD0 and LOD1 only: LOD0 keeps all bark and the first n leaflet hull cards (random
    nested order, survivors scaled up about their centroid so visible area is preserved) so total
    tris <= cap; LOD1 keeps RECOOK_LOD1_SHARE of those cards with the bark chain of the full cook.
    LOD2/LOD3/far are untouched. Gates: cap, coverage vs the source, LOD1 < LOD0, node count."""
    source, outdir = Path(source), Path(outdir)
    outdir.mkdir(parents=True, exist_ok=True)
    stem = source.name.replace('lod0', '{}')
    m0 = load(source, texdir)
    base = m0['meshes']
    c, h = window_of(m0)
    diag = 2 * h / 1.03
    leaves = [i for i, m in enumerate(base) if m['cls'] == 'leaf']
    barks = [i for i, m in enumerate(base) if m['cls'] == 'bark']
    cards = {i: card_hulls(base[i], m0['tex'][base[i]['tex']]) for i in leaves}
    rng = np.random.default_rng(1114)
    order = {i: rng.permutation(cards[i]['nc']) for i in leaves}
    ncards = sum(cards[i]['nc'] for i in leaves)
    bark0 = tris(base, 'bark')
    bark_cap = int(cap * RECOOK_BARK_SHARE)
    budget = (cap - bark_cap) // 2
    f0 = min(1., budget / ncards)
    n0 = {i: max(1, int(cards[i]['nc'] * f0)) for i in leaves}
    n1 = {i: max(1, int(n0[i] * RECOOK_LOD1_SHARE)) for i in leaves}
    prev = {i: dedupe_tris(base[i]['attrs']['POSITION'], base[i]['idx']) for i in barks}
    lvl = {0: [], 1: []}
    for i, m in enumerate(base):
        if m['cls'] == 'leaf':
            for L, n in ((0, n0), (1, n1)):
                attrs, idx, scale = leaf_level(m, cards[i], order[i], n_keep=n[i])
                lvl[L].append(dict(m, attrs=attrs, idx=idx, scale=scale))
        else:
            share = len(m['idx']) // 3 / bark0
            tgt0 = max(4, int(bark_cap * share))
            idx0, _ = simplify_bark(m['attrs'], prev[i], tgt0, BARK_ERR[1] * diag, True, True)
            idx1, _ = simplify_bark(m['attrs'], idx0, max(4, int(tgt0 * RECOOK_LOD1_BARK)), BARK_ERR[2] * diag, True, True)
            for L, ix in ((0, idx0), (1, idx1)):
                attrs, cidx = compact(m['attrs'], ix)
                lvl[L].append(dict(m, attrs=attrs, idx=cidx))
    shutil.copyfile(source, outdir / stem.format('orig'))
    models = {}
    for L in (0, 1):
        p = outdir / stem.format(LEVELS[L])
        write_level(m0, lvl[L], p)
        models[L] = load(p, texdir)
    fails, report = [], dict(source=str(source), cap=cap, source_tris=tris(base), cards_source=ncards,
                             cards_lod0=sum(n0.values()), cards_lod1=sum(n1.values()), levels={})
    nodes0 = sum('mesh' in n for n in m0['doc']['nodes'])
    for L in (0, 1):
        ms = models[L]['meshes']
        row = dict(level=LEVELS[L], tris=tris(ms), bark_tris=tris(ms, 'bark'), leaf_tris=tris(ms, 'leaf'),
                   file_bytes=(outdir / stem.format(LEVELS[L])).stat().st_size, shape_nodes=len(ms),
                   leaf_scales=[round(m['scale'], 2) for m in lvl[L] if 'scale' in m],
                   coverage_error=coverage_error(m0, models[L]))
        if row['tris'] > cap:
            fails.append(f'{LEVELS[L]} tris {row["tris"]} > cap {cap}')
        if row['coverage_error']['mean'] > RECOOK_GATE_COVERAGE[L]:
            fails.append(f'coverage {LEVELS[L]} {row["coverage_error"]["mean"]:.3f} > {RECOOK_GATE_COVERAGE[L]}')
        if row['shape_nodes'] != nodes0:
            fails.append(f'shape nodes {LEVELS[L]} {row["shape_nodes"]} != {nodes0}')
        report['levels'][LEVELS[L]] = row
        log(json.dumps(row))
    if report['levels']['lod1']['tris'] >= report['levels']['lod0']['tris']:
        fails.append('chain not monotonic lod0 -> lod1')
    report['gates'] = dict(failed=fails, passed=not fails, coverage_bound=RECOOK_GATE_COVERAGE)
    (outdir / stem.format('recook.report').replace('.glb', '.json')).write_text(json.dumps(report, indent=1))
    if sheet:
        contact_sheet({0: m0, 1: models[0], 2: models[1], 3: models[1], 4: models[1]}, outdir / stem.format('recook.sheet').replace('.glb', '.png'))
    return report


def mid_budget(source_tris, share=MID_SHARE, bark_share=MID_BARK_SHARE):
    """-> (bark_tris, max_cards): the mid LOD tri target split into bark tris and 2-tri leaf cards."""
    target = int(source_tris * share)
    bark = int(target * bark_share)
    return bark, (target - bark) // 2


def cook_mid_lod(source, texdir, outdir, share=MID_SHARE, sheet=False, log=print):
    """Cook one intermediate LOD (<stem>_mid.glb) at `share` of the source LOD0 triangles: the first n leaflet
    hull cards of the same nested order as recook_lod0 (survivors scaled up about their centroid, so visible
    leaf area is preserved) plus bark simplified to its budget. The source and the other levels are untouched.
    Gates: tris <= share * source, coverage vs the source <= MID_GATE_COVERAGE, node count."""
    source, outdir = Path(source), Path(outdir)
    outdir.mkdir(parents=True, exist_ok=True)
    stem = source.name.replace('lod0', '{}')
    m0 = load(source, texdir)
    base = m0['meshes']
    c, h = window_of(m0)
    diag = 2 * h / 1.03
    leaves = [i for i, m in enumerate(base) if m['cls'] == 'leaf']
    barks = [i for i, m in enumerate(base) if m['cls'] == 'bark']
    cards = {i: card_hulls(base[i], m0['tex'][base[i]['tex']]) for i in leaves}
    rng = np.random.default_rng(1114)
    order = {i: rng.permutation(cards[i]['nc']) for i in leaves}
    ncards = sum(cards[i]['nc'] for i in leaves)
    src_tris = tris(base)
    bark_cap, max_cards = mid_budget(src_tris, share)
    f = min(1., max_cards / ncards)
    bark0 = tris(base, 'bark')
    out = []
    for i, m in enumerate(base):
        if m['cls'] == 'leaf':
            attrs, idx, scale = leaf_level(m, cards[i], order[i], n_keep=max(1, int(cards[i]['nc'] * f)))
            out.append(dict(m, attrs=attrs, idx=idx, scale=scale))
        else:
            tgt = max(4, int(bark_cap * (len(m['idx']) // 3) / bark0))
            idx, _ = simplify_bark(m['attrs'], dedupe_tris(m['attrs']['POSITION'], m['idx']), tgt, BARK_ERR[1] * diag, True, True)
            attrs, cidx = compact(m['attrs'], idx)
            out.append(dict(m, attrs=attrs, idx=cidx))
    p = outdir / stem.format('mid')
    write_level(m0, out, p)
    mm = load(p, texdir)
    row = dict(level='mid', tris=tris(mm['meshes']), bark_tris=tris(mm['meshes'], 'bark'), leaf_tris=tris(mm['meshes'], 'leaf'),
               file_bytes=p.stat().st_size, shape_nodes=len(mm['meshes']), leaf_scales=[round(m['scale'], 2) for m in out if 'scale' in m],
               coverage_error=coverage_error(m0, mm))
    fails = []
    if row['tris'] > share * src_tris:
        fails.append(f'mid tris {row["tris"]} > {share * src_tris:.0f}')
    if row['coverage_error']['mean'] > MID_GATE_COVERAGE:
        fails.append(f'coverage mid {row["coverage_error"]["mean"]:.3f} > {MID_GATE_COVERAGE}')
    if row['shape_nodes'] != sum('mesh' in n for n in m0['doc']['nodes']):
        fails.append(f'shape nodes mid {row["shape_nodes"]}')
    log(json.dumps(row))
    report = dict(source=str(source), share=share, source_tris=src_tris, cards_source=ncards, level=row,
                  gates=dict(failed=fails, passed=not fails, coverage_bound=MID_GATE_COVERAGE))
    (outdir / stem.format('mid.report').replace('.glb', '.json')).write_text(json.dumps(report, indent=1))
    if sheet:
        contact_sheet({0: m0, 1: mm, 2: mm, 3: mm, 4: mm}, outdir / stem.format('mid.sheet').replace('.glb', '.png'))
    return report


# --------------------------------------------------------------------------- tet canopy proxy (TT-2)
# Offline cook of a coarse tetrahedral canopy volume per species (plan TREE-BVH-TETRA-1219 sections 3, 6 row TT-2):
# alpha-weighted leaf area is voxelized into a per-cell extinction sigma, the occupied cells are split into 5 tets
# each (parity-alternating, so shared faces conform), and face adjacency + the boundary hull are stored.
TET_MAGIC = b'TTP1'
TET_GAIN = 1.0                       # sigma = gain * (alpha area / 2) / cell volume (isotropic flat leaves)
# 5-tet cube split; corner id = x + 2y + 4z. The odd-parity cell mirrors x so neighbouring faces use the same diagonal.
_TET5 = np.array([[0, 1, 2, 4], [3, 1, 2, 7], [5, 1, 4, 7], [6, 2, 4, 7], [1, 2, 4, 7]])
_CORNER = np.array([[x, y, z] for z in (0, 1) for y in (0, 1) for x in (0, 1)])
TET_SAMPLES = 16                     # alpha samples per card side during voxelization


def bounds_grid(P, ncell):
    lo, hi = P.min(0).astype(np.float64), P.max(0).astype(np.float64)
    cell = float((hi - lo).max()) / ncell
    dims = np.maximum(1, np.ceil((hi - lo) / cell - 1e-9).astype(int))
    return lo - 1e-6 * cell, cell, tuple(int(d) for d in dims)


def voxelize_leaf_area(meshes, texs, origin, cell, dims, samples=TET_SAMPLES):
    """Alpha-weighted leaf card area per cell. Cards are the 4-vertex quads of the LOD files (6 indices each)."""
    area = np.zeros(dims)
    g = (np.arange(samples) + .5) / samples
    u, v = (a.ravel() for a in np.meshgrid(g, g))
    w = np.stack([(1 - u) * (1 - v), u * (1 - v), u * v, (1 - u) * v], 1)       # (S,4) bilinear
    dims_a = np.array(dims)
    for m in meshes:
        if m['cls'] != 'leaf' or not len(m['idx']):
            continue
        P = m['attrs']['POSITION'].astype(np.float64).reshape(-1, 4, 3)
        UV = m['attrs']['TEXCOORD_0'].astype(np.float64).reshape(-1, 4, 2)
        tex = texs[m['tex']]
        A = np.linalg.norm(np.cross(P[:, 1] - P[:, 0], P[:, 3] - P[:, 0]), axis=1)
        for s0 in range(0, len(P), 2000):
            sl = slice(s0, s0 + 2000)
            pos = np.einsum('sk,nkj->nsj', w, P[sl])
            op = alpha_at(tex, np.einsum('sk,nkj->nsj', w, UV[sl]))
            cid = np.floor((pos - origin) / cell).astype(int).clip(0, dims_a - 1)
            wt = (A[sl][:, None] / len(w) * op).ravel()
            np.add.at(area, (cid[..., 0].ravel(), cid[..., 1].ravel(), cid[..., 2].ravel()), wt)
    return area


def grid_tet_mesh(dens, origin, cell, gain=TET_GAIN):
    """Tets for every cell with dens > 0 (dens = extinction per unit length, before gain). Returns the proxy dict."""
    nx, ny, nz = dens.shape
    occ = np.argwhere(dens > 0)
    parity = occ.sum(1) & 1
    lat = (occ[:, None, :] + _CORNER[None]).reshape(-1, 3)
    vid = (lat[:, 0] + (nx + 1) * (lat[:, 1] + (ny + 1) * lat[:, 2])).reshape(len(occ), 8)
    mirror = np.where(parity[:, None] == 1, np.arange(8)[None] ^ 1, np.arange(8)[None])   # odd cells: swap x
    corners = np.take_along_axis(vid, mirror, 1)                                         # (ncell,8)
    tets = corners[:, _TET5].reshape(-1, 4)
    rho = dens[tuple(occ.T)].repeat(5)
    used, inv = np.unique(tets, return_inverse=True)
    tets = inv.reshape(-1, 4).astype(np.uint32)
    lx, rem = used % (nx + 1), used // (nx + 1)
    verts = (origin + cell * np.stack([lx, rem % (ny + 1), rem // (ny + 1)], 1)).astype(np.float32)
    vd = verts.astype(np.float64)
    vol = np.linalg.det(vd[tets[:, 1:]] - vd[tets[:, :1]])
    neg = vol < 0                                                                        # positive orientation
    tets[neg, 2], tets[neg, 3] = tets[neg, 3].copy(), tets[neg, 2].copy()
    fv = np.stack([np.delete(tets, f, axis=1) for f in range(4)], 1)                    # (nt,4,3); face f is opposite vertex f
    key = np.sort(fv, axis=2).reshape(-1, 3)
    order = np.lexsort(key.T[::-1])
    ks = key[order]
    same = (ks[1:] == ks[:-1]).all(1)
    assert not (same[1:] & same[:-1]).any(), 'face shared by more than two tets'
    adj = np.full(len(key), -1, np.int32)
    a, b = order[:-1][same], order[1:][same]
    adj[a], adj[b] = b // 4, a // 4
    adj = adj.reshape(-1, 4)
    bt, bf = np.nonzero(adj < 0)
    hull = fv[bt, bf].astype(np.uint32)
    e1, e2 = vd[hull[:, 1]] - vd[hull[:, 0]], vd[hull[:, 2]] - vd[hull[:, 0]]
    flip = (np.cross(e1, e2) * (vd[tets[bt, bf]] - vd[hull[:, 0]])).sum(1) > 0           # normal must point away from the tet
    hull[flip, 1], hull[flip, 2] = hull[flip, 2].copy(), hull[flip, 1].copy()
    return dict(verts=verts, tets=tets, adj=adj, sigma=(rho * gain).astype(np.float32), hull=hull,
                hull_tet=bt.astype(np.int32), cell=float(cell), gain=float(gain), dens=rho.astype(np.float32))


def rescale_gain(proxy, gain):
    return dict(proxy, sigma=(proxy['dens'] * gain).astype(np.float32), gain=float(gain))


def build_tet_proxy(model, ncell=10, gain=TET_GAIN):
    leaves = [m for m in model['meshes'] if m['cls'] == 'leaf']
    P = np.concatenate([m['attrs']['POSITION'] for m in leaves])
    org, cell, dims = bounds_grid(P, ncell)
    area = voxelize_leaf_area(leaves, model['tex'], org, cell, dims)
    return grid_tet_mesh(area / 2 / cell ** 3, org, cell, gain)


_HDR = '<4s5I8f'
_FIELDS = (('verts', '<f4', 3), ('tets', '<u4', 4), ('adj', '<i4', 4), ('sigma', '<f4', 1), ('dens', '<f4', 1), ('hull', '<u4', 3), ('hull_tet', '<i4', 1))


def write_tetproxy(path, p):
    v = p['verts']
    hdr = struct.pack(_HDR, TET_MAGIC, 1, len(v), len(p['tets']), len(p['hull']), 0, p['gain'], p['cell'], *v.min(0), *v.max(0))
    with open(path, 'wb') as f:
        f.write(hdr)
        for k, dt, _ in _FIELDS:
            f.write(np.ascontiguousarray(p[k], dt).tobytes())


def read_tetproxy(path):
    raw = Path(path).read_bytes()
    n = struct.calcsize(_HDR)
    magic, ver, nv, nt, nh, _, gain, cell, *_bb = struct.unpack(_HDR, raw[:n])
    assert magic == TET_MAGIC and ver == 1
    counts = dict(verts=nv, tets=nt, adj=nt, sigma=nt, dens=nt, hull=nh, hull_tet=nh)
    off, out = n, dict(gain=gain, cell=cell)
    for k, dt, w in _FIELDS:
        a = np.frombuffer(raw, dt, counts[k] * w, off)
        off += a.nbytes
        out[k] = a.reshape(counts[k], w).copy() if w > 1 else a.copy()
    assert off == len(raw)
    return out


def _planes(p):
    V = p['verts'].astype(np.float64)[p['tets']]                     # (nt,4,3)
    nrm, off = np.zeros((len(V), 4, 3)), np.zeros((len(V), 4))
    for f in range(4):
        a, b, c_ = (V[:, i] for i in range(4) if i != f)
        n = np.cross(b - a, c_ - a)
        n *= np.where(((V[:, f] - a) * n).sum(1) > 0, -1, 1)[:, None]
        n /= np.linalg.norm(n, axis=1, keepdims=True)
        nrm[:, f], off[:, f] = n, (n * a).sum(1)
    return nrm, off


def _chords(nrm, off, o, d):
    """o (N,3), d (3) -> per tet entry t, exit t, exit face (N,nt)."""
    den = nrm @ d                                                    # (nt,4)
    num = off[None] - np.einsum('nj,tfj->ntf', o, nrm)
    par = np.abs(den) < 1e-12
    with np.errstate(divide='ignore', invalid='ignore'):
        t = num / den[None]
    out_ = np.where(par[None] | (den[None] < 0), np.inf, t)
    in_ = np.where(par[None] | (den[None] > 0), -np.inf, t)
    miss = (par[None] & (num < 0)).any(2)
    te, tx = in_.max(2), out_.min(2)
    return np.where(miss, np.inf, te), np.where(miss, -np.inf, tx), out_.argmin(2)


def proxy_optical_depth(p, o, d, chunk=128):
    """Sum of sigma * chord over every tet for the lines o + t d (the exact value the adjacency walk must reproduce)."""
    nrm, off = _planes(p)
    o = np.asarray(o, np.float64)
    tau = np.zeros(len(o))
    for s in range(0, len(o), chunk):
        te, tx, _ = _chords(nrm, off, o[s:s + chunk], np.asarray(d, np.float64))
        tau[s:s + chunk] = (np.maximum(tx - te, 0) * p['sigma'][None]).sum(1)
    return tau


def chord_matrix(p, o, d, chunk=500):
    """Sparse (rays, tets) chord lengths, so tau = L @ sigma for any sigma (the linear map the sigma fit works in)."""
    nrm, off = _planes(p)
    o = np.asarray(o, np.float64)
    rows = []
    for s in range(0, len(o), chunk):
        te, tx, _ = _chords(nrm, off, o[s:s + chunk], np.asarray(d, np.float64))
        L = np.maximum(tx - te, 0)
        L[~np.isfinite(L)] = 0
        rows.append(sp.csr_matrix(L))
    return sp.vstack(rows).tocsr()


TET_FIT_ITERS = 60
TET_SIGMA_FLOOR = 1e-6               # fitted sigma stays strictly positive


def fit_sigma(proxy, L, T, iters=TET_FIT_ITERS):
    """Per-tet sigma >= 0 minimizing sum (exp(-L sigma) - T)^2 over the training rays, started at the voxel density.
    L (rays,tets) chord lengths, T the brute-force beam transmittance of the same rays."""
    from scipy.optimize import least_squares
    s0 = proxy['dens'].astype(np.float64)

    def res(s):
        return np.exp(-(L @ s)) - T

    def jac(s):
        return -sp.diags(np.exp(-(L @ s))) @ L
    r = least_squares(res, s0, jac=jac, bounds=(0, np.inf), method='trf', tr_solver='lsmr', max_nfev=iters)
    return dict(proxy, sigma=np.maximum(r.x, TET_SIGMA_FLOOR).astype(np.float32), gain=1.0)


def walk_optical_depth(p, o, d, step_cap=4096):
    """One ray through the tet mesh by face adjacency (the TT-3 runtime pattern: find the entry tet, step to the neighbour
    across the exit face, re-enter via the next hull face when the ray leaves the mesh)."""
    nrm, off = _planes(p)
    te, tx, face = (a[0] for a in _chords(nrm, off, np.asarray(o, np.float64)[None], np.asarray(d, np.float64)))
    tau, t_cur, steps = 0., -np.inf, 0
    while steps < step_cap:
        cand = np.nonzero((tx - te > 1e-9) & (te > t_cur + 1e-9))[0]
        if not len(cand):
            break
        t = int(cand[np.argmin(te[cand])])
        while t >= 0 and steps < step_cap:
            tau += p['sigma'][t] * (tx[t] - max(te[t], t_cur))
            t_cur = tx[t]
            t = int(p['adj'][t, face[t]])
            steps += 1
    return tau


# --------------------------------------------------------------------------- tet proxy offline check
TET_TRAIN_DIRS = ((20., 55.), (140., 40.), (260., 70.))                    # (azimuth, sun elevation) used to fit the single gain
TET_FIT_DIRS = tuple((float(a), float(e)) for a in range(20, 360, 40) for e in (25, 45, 65, 80))   # per-tet sigma fit; disjoint from EVAL
TET_FIT_RAYS = 3000
TET_EVAL_DIRS = ((60., 35.), (110., 60.), (200., 25.), (300., 50.), (340., 75.))
TET_SHEET_DIRS = ((30., 60.), (150., 30.))
TET_HIST_EDGES = (0, .05, .10, .15, .20, .25, .30, .40, .50, 1.0001)
TET_KILL_P95 = .25


def _proj_pixels(P, r, u, win, res):
    cx, cy, half = win
    return (P @ r - cx) / half * .5 * res + res / 2, res / 2 - (P @ u - cy) / half * .5 * res


def _sun_raster(leafmodel, proxy, az, el, res):
    """Brute-force reference for one sun direction: ortho alpha-cut coverage along the sun, plus the beam-filtered version
    (footprint = one proxy cell, the soft-shadow resolution the proxy is meant to reproduce)."""
    from scipy.ndimage import uniform_filter
    r, u, d = view_basis(az, el)
    cc, h = window_of(leafmodel)
    win = view_window(cc, h, az, el)
    cov = rasterize(leafmodel, az, el, win, res)
    foot = int(np.clip(round(proxy['cell'] / (2 * h / res)), 2, 24))
    return dict(r=r, u=u, d=d, win=win, cov=cov, beam=uniform_filter(cov.astype(np.float32), foot, mode='constant'), foot=foot)


def _lookup(ref, o, res):
    fx, fy = _proj_pixels(o, ref['r'], ref['u'], ref['win'], res)
    ix, iy = np.floor(fx).astype(int), np.floor(fy).astype(int)
    ok = (ix >= 0) & (ix < res) & (iy >= 0) & (iy < res)
    ixc, iyc = ix.clip(0, res - 1), iy.clip(0, res - 1)
    return np.where(ok, 1 - ref['beam'][iyc, ixc], 1.), np.where(ok, 1 - ref['cov'][iyc, ixc], 1.)


def tet_rays(leafmodel, proxy, dirs, nrays, rng, res):
    """Chord matrix (rays, tets) plus brute beam T and single-ray T for random sun rays over the hull's projected bounding box."""
    Ls, tb, t1 = [], [], []
    V = proxy['verts'].astype(np.float64)
    for az, el in dirs:
        ref = _sun_raster(leafmodel, proxy, az, el, res)
        xr, yu = V @ ref['r'], V @ ref['u']
        x = rng.uniform(xr.min(), xr.max(), nrays)
        y = rng.uniform(yu.min(), yu.max(), nrays)
        o = x[:, None] * ref['r'] + y[:, None] * ref['u']
        Ls.append(chord_matrix(proxy, o, ref['d']))
        b, s = _lookup(ref, o, res)
        tb.append(b)
        t1.append(s)
    return sp.vstack(Ls).tocsr(), np.concatenate(tb), np.concatenate(t1)


def tet_error(tau, gain, tb):
    e = np.abs(np.exp(-gain * tau) - tb)
    hit = tau > 0
    eh = e[hit]
    hist = np.histogram(eh, bins=TET_HIST_EDGES)[0]
    return dict(rays=int(len(e)), rays_hit_hull=int(hit.sum()), mean_all=float(e.mean()), mean_hit=float(eh.mean()),
                p95_hit=float(np.percentile(eh, 95)), p99_hit=float(np.percentile(eh, 99)), max_hit=float(eh.max()),
                hist_edges=list(TET_HIST_EDGES), hist_hit=[int(x) for x in hist])


def fit_gain(tau, tb):
    hit = tau > 0
    gs = np.geomspace(.05, 20, 161)
    cost = [np.abs(np.exp(-g * tau[hit]) - tb[hit]).mean() for g in gs]
    return float(gs[int(np.argmin(cost))])


def tet_sheet(leafmodel, proxy, path, res=1024, n=160, tile=256):
    """Top-down ground shadow sheet: per sun direction, brute force | proxy | |error| over a ground plane under the tree."""
    V = proxy['verts'].astype(np.float64)
    lo, hi = V.min(0), V.max(0)
    ground = hi[1]                                                       # source trees grow toward -Y
    rows = []
    for az, el in TET_SHEET_DIRS:
        ref = _sun_raster(leafmodel, proxy, az, el, res)
        reach = (hi[1] - lo[1]) / np.tan(np.radians(el))
        ctr = (lo + hi) / 2
        half = max(hi[0] - lo[0], hi[2] - lo[2]) / 2 + reach
        gx, gz = np.meshgrid(np.linspace(ctr[0] - half, ctr[0] + half, n), np.linspace(ctr[2] + half, ctr[2] - half, n))
        o = np.stack([gx.ravel(), np.full(n * n, ground), gz.ravel()], 1)
        tb, _ = _lookup(ref, o, res)
        tp = np.exp(-proxy_optical_depth(proxy, o, ref['d']))
        err = np.abs(tp - tb)
        im = [np.repeat(np.repeat(a.reshape(n, n), tile // n + 1, 0), tile // n + 1, 1)[:tile, :tile] for a in (tb, tp, err)]
        heat = np.clip(im[2] / .5, 0, 1)
        rgb = [np.stack([x, x, x], 2) for x in im[:2]] + [np.stack([heat, heat * .4, 1 - heat], 2)]
        rows.append(np.concatenate(rgb, 1))
    Image.fromarray((np.concatenate(rows, 0).clip(0, 1) * 255).astype(np.uint8)).save(path)


def tet_error_sources(tau, tb):
    """Where the error lives: signed mean and p95 of |exp(-tau) - T| binned by proxy optical depth and by brute-force T."""
    e = np.exp(-tau) - tb
    hit = tau > 0
    out = dict(by_tau=[], by_brute_T=[])
    for key, v, edges in (('by_tau', tau, (0, .1, .3, .6, 1, 2, 4, 8, 1e9)), ('by_brute_T', tb, (0, .2, .5, .8, .95, 1.01))):
        for lo, hi in zip(edges[:-1], edges[1:]):
            m = hit & (v >= lo) & (v < hi)
            if m.any():
                out[key].append(dict(lo=lo, hi=hi if hi < 1e8 else None, n=int(m.sum()), signed_mean=float(e[m].mean()),
                                     p95_abs=float(np.percentile(np.abs(e[m]), 95))))
    return out


def tet_proxy_cook(source, texdir, outdir, proofdir, species=None, ncell=18, nrays=2000, res=1024, fit=True, log=print):
    """Cook <species>.tetproxy.bin from a species LOD2 file and measure it against brute-force alpha-cut sun rays.
    fit=True adds the per-tet sigma fit (trained on TET_FIT_DIRS, scored on the disjoint TET_EVAL_DIRS)."""
    import time
    source, outdir, proofdir = Path(source), Path(outdir), Path(proofdir)
    outdir.mkdir(parents=True, exist_ok=True)
    proofdir.mkdir(parents=True, exist_ok=True)
    species = species or source.parent.name
    t0 = time.perf_counter()
    model = load(source, texdir)
    t_load = time.perf_counter() - t0
    leaves = dict(model, meshes=[m for m in model['meshes'] if m['cls'] == 'leaf'])
    t1 = time.perf_counter()
    proxy = build_tet_proxy(model, ncell)
    t_build = time.perf_counter() - t1
    rng = np.random.default_rng(1219)
    t2 = time.perf_counter()
    L_tr, tb_tr, _ = tet_rays(leaves, proxy, TET_TRAIN_DIRS, nrays, rng, res)
    L_ev, tb_ev, tb1_ev = tet_rays(leaves, proxy, TET_EVAL_DIRS, nrays, rng, res)
    dens = proxy['dens'].astype(np.float64)
    tau_ev = L_ev @ dens
    gain = fit_gain(L_tr @ dens, tb_tr)
    rep = dict(species=species, source=str(source), ncell=ncell, cell=proxy['cell'], leaf_cards=sum(len(m['idx']) // 6 for m in leaves['meshes']),
               verts=len(proxy['verts']), tets=len(proxy['tets']), hull_tris=len(proxy['hull']), sigma_mean=float(proxy['dens'].mean()),
               load_s=round(t_load, 2), build_s=round(t_build, 2),
               gain_fit=gain, rays_per_dir=nrays,
               pass1_gain1=tet_error(tau_ev, 1., tb_ev), pass2_gain_fit=tet_error(tau_ev, gain, tb_ev),
               single_ray_binary_mean_abs_err_gain_fit=float(np.abs(np.exp(-gain * tau_ev) - tb1_ev)[tau_ev > 0].mean()),
               error_sources_gain1=tet_error_sources(tau_ev, tb_ev))
    proxy = rescale_gain(proxy, gain)
    if fit:
        L_fit, tb_fit, _ = tet_rays(leaves, proxy, TET_FIT_DIRS, TET_FIT_RAYS, np.random.default_rng(7), res)
        t3 = time.perf_counter()
        proxy = fit_sigma(proxy, L_fit, tb_fit)
        rep['fit_s'] = round(time.perf_counter() - t3, 2)
        tau_f = L_ev @ proxy['sigma'].astype(np.float64)
        rep['pass3_sigma_fit'] = tet_error(tau_f, 1., tb_ev)
        rep['error_sources_sigma_fit'] = tet_error_sources(tau_f, tb_ev)
        rep['fit_rays'] = int(L_fit.shape[0])
        rep['single_ray_binary_mean_abs_err_sigma_fit'] = float(np.abs(np.exp(-tau_f) - tb1_ev)[tau_f > 0].mean())
        rep['sigma_fit_min_max_mean'] = [float(proxy['sigma'].min()), float(proxy['sigma'].max()), float(proxy['sigma'].mean())]
    rep['eval_s'] = round(time.perf_counter() - t2, 2)
    path = outdir / f'{species}.tetproxy.bin'
    t3 = time.perf_counter()
    write_tetproxy(path, proxy)
    rep['write_s'] = round(time.perf_counter() - t3, 3)
    rep['cook_s'] = round(t_load + t_build + rep['write_s'] + rep.get('fit_s', 0), 2)
    rep['bin_bytes'] = path.stat().st_size
    rep['lod2_mesh_bytes'] = geometry_bytes(leaves['meshes'])
    rep['bin_over_lod2_mesh'] = round(rep['bin_bytes'] / max(1, rep['lod2_mesh_bytes']), 3)
    back = read_tetproxy(path)
    walk = [abs(walk_optical_depth(back, o, d) - proxy_optical_depth(back, o[None], d)[0]) for o, d in
            zip(rng.uniform(back['verts'].min(0), back['verts'].max(0), (100, 3)), (lambda v: v / np.linalg.norm(v, axis=1, keepdims=True))(rng.normal(size=(100, 3))))]
    rep['adjacency_walk_vs_chord_sum_max_abs_diff'] = float(max(walk))
    tet_sheet(leaves, proxy, proofdir / f'{species}.shadowsheet.png', res)
    final = rep['pass3_sigma_fit'] if fit else rep['pass2_gain_fit']
    rep['final_pass'] = 'sigma_fit' if fit else 'gain_fit'
    rep['killed'] = final['p95_hit'] > TET_KILL_P95
    (proofdir / f'{species}.tt2b.json').write_text(json.dumps(rep, indent=1))
    log(json.dumps({k: v for k, v in rep.items() if not isinstance(v, dict)}))
    log('pass1 gain=1   ' + json.dumps({k: v for k, v in rep['pass1_gain1'].items() if k.startswith(('mean', 'p9', 'max'))}))
    log(f'pass2 gain={gain:.3f} ' + json.dumps({k: v for k, v in rep['pass2_gain_fit'].items() if k.startswith(('mean', 'p9', 'max'))}))
    if fit:
        log('pass3 sigma fit ' + json.dumps({k: v for k, v in rep['pass3_sigma_fit'].items() if k.startswith(('mean', 'p9', 'max'))}))
    return rep


def contact_sheet(models, path, tile=320):
    c, h = window_of(models[0])
    views = [(30., 15.), (150., 15.), (0., 90.)]
    sheet = np.full((tile * len(views), tile * 5, 3), .5, np.float32)
    for r_, (az, el) in enumerate(views):
        win = view_window(c, h, az, el)
        light = np.array([.4, .8, .4]) / np.linalg.norm([.4, .8, .4])
        for L in range(5):
            img = rasterize(models[L], az, el, win, tile, color=True, light=light)
            blank = img.sum(2) == 0
            img[blank] = .5
            sheet[r_ * tile:(r_ + 1) * tile, L * tile:(L + 1) * tile] = img
    Image.fromarray((sheet.clip(0, 1) * 255).astype(np.uint8)).save(path)


if __name__ == '__main__':
    if '--tet-proxy' in sys.argv:
        import argparse
        ap = argparse.ArgumentParser()
        ap.add_argument('--tet-proxy', action='store_true')
        ap.add_argument('source'), ap.add_argument('texdir'), ap.add_argument('outdir')
        ap.add_argument('--species'), ap.add_argument('--proofs')
        ap.add_argument('--ncell', type=int, default=18), ap.add_argument('--rays', type=int, default=2000)
        ap.add_argument('--no-fit', action='store_true')
        a = ap.parse_args()
        rep = tet_proxy_cook(a.source, a.texdir, a.outdir, a.proofs or Path(a.outdir) / 'proofs', a.species, a.ncell, a.rays, fit=not a.no_fit)
        if rep['killed']:
            print(f'KILL: {rep["species"]} p95 {(rep.get("pass3_sigma_fit") or rep["pass2_gain_fit"])["p95_hit"]:.3f} > {TET_KILL_P95}')
        sys.exit(3 if rep['killed'] else 0)
    if '--dedup-lod0' in sys.argv:
        r = dedup_lod0(sys.argv[1], sys.argv[2], sys.argv[3])
        sys.exit(0)
    if '--mid-lod' in sys.argv:
        k = sys.argv.index('--mid-lod') + 1
        share = float(sys.argv[k]) if k < len(sys.argv) and not sys.argv[k].startswith('--') else MID_SHARE
        rep = cook_mid_lod(sys.argv[1], sys.argv[2], sys.argv[3], share, sheet='--sheet' in sys.argv)
    elif '--recook-lod0' in sys.argv:
        k = sys.argv.index('--recook-lod0') + 1
        cap = int(sys.argv[k]) if k < len(sys.argv) and sys.argv[k].isdigit() else RECOOK_CAP_TRIS
        rep = recook_lod0(sys.argv[1], sys.argv[2], sys.argv[3], cap, sheet='--sheet' in sys.argv)
    else:
        rep = cook(sys.argv[1], sys.argv[2], sys.argv[3], sheet='--sheet' in sys.argv)
    for f in rep['gates']['failed']:
        print('GATE FAIL:', f)
    print('GATES', 'PASS' if rep['gates']['passed'] else 'FAIL')
    sys.exit(0 if rep['gates']['passed'] else 1)
