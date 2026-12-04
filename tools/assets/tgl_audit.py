#!/usr/bin/env python3
"""Audit of data/tgl/128 KTX2 sidecars against their stock TGAs (read-only; writes a markdown table).

  tgl_audit.py <install> <audit.md> [--tree-upscale data/texture_pins/tree-upscale.json]

Classes: (a) cook of a same-stem stock TGA, (b) STOCK-TREE-UPSCALE atlas (higher resolution than its TGA by design),
(c) imported texture with no TGA twin, (d) anything else (twin of another size, undecodable).
"""
import argparse
import json
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import numpy as np
import pack_assets as pa


def classify(stem, ktx_wh, twin_wh, tree_stems):
    """Class letter of a sidecar: stem, (w, h) of the sidecar, (w, h) of the same-stem TGA or None."""
    if stem in tree_stems:
        return 'b'
    if twin_wh is None:
        return 'c'
    return 'a' if tuple(ktx_wh) == tuple(twin_wh) else 'd'


def errors(sidecar_rgba, source_rgba):
    """(max, mean, psnr) over the four channels at mip 0; zero error is the lossless bar."""
    d = np.abs(sidecar_rgba.astype(np.int16) - source_rgba.astype(np.int16))
    return int(d.max()), float(d.mean()), pa.psnr(sidecar_rgba, source_rgba, 4)


def audit(install, tree_stems):
    d = Path(install) / 'data' / 'tgl' / '128'
    rows = []
    for k in sorted(d.glob('*.ktx2')):
        data = k.read_bytes()
        fmt, sc, w, h, raws = pa.read_ktx2_levels(data)
        tga = d / (k.stem + '.tga')
        if not tga.is_file():
            tga = d / '_tga_slim_backup' / (k.stem + '.tga')
        twin_wh, err = None, None
        if tga.is_file():
            src, _ = pa.load_source(tga.read_bytes(), '.tga')
            twin_wh = (src.shape[1], src.shape[0])
            lv = pa.ktx2_to_levels(data)
            if lv and lv[0][0].shape == src.shape:
                err = errors(lv[0][0], src)
        rows.append({'stem': k.stem, 'fmt': fmt, 'sc': sc, 'w': w, 'h': h, 'mips': len(raws), 'bytes': len(data),
                     'twin': twin_wh, 'err': err, 'cls': classify(k.stem, (w, h), twin_wh, tree_stems)})
    return rows


def render(rows):
    out = ['# data/tgl/128 KTX2 audit', '', f'{len(rows)} sidecars.', '',
           '| class | meaning | count | formats | bytes | mean max err | worst max err | lossless at mip 0 |', '|---|---|---|---|---|---|---|---|']
    meaning = {'a': 'cook of a same-stem stock TGA', 'b': 'STOCK-TREE-UPSCALE 1024 atlas', 'c': 'imported, no TGA twin', 'd': 'other (size differs from its TGA)'}
    for c in 'abcd':
        r = [x for x in rows if x['cls'] == c]
        if not r:
            continue
        e = [x['err'] for x in r if x['err']]
        fm = Counter(f"vk{x['fmt']} {x['w']}x{x['h']} mips{x['mips']}" for x in r).most_common(4)
        mean = f"{sum(x[0] for x in e) / len(e):.1f}" if e else "-"
        out.append(f"| {c} | {meaning[c]} | {len(r)} | {'; '.join(f'{k} x{n}' for k, n in fm)} | {sum(x['bytes'] for x in r)} | "
                   f"{mean} | {max((x[0] for x in e), default='-')} | {sum(1 for x in e if x[0] == 0)} / {len(e)} |")
    return '\n'.join(out) + '\n'


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('install'); ap.add_argument('out')
    ap.add_argument('--tree-upscale', default=str(Path(__file__).resolve().parents[2] / 'data/texture_pins/tree-upscale.json'))
    a = ap.parse_args(argv)
    trees = set(json.loads(Path(a.tree_upscale).read_text()))
    rows = audit(a.install, trees)
    Path(a.out).write_text(render(rows), encoding='utf-8')
    Path(a.out).with_suffix('.json').write_text(json.dumps(rows), encoding='utf-8')
    print(render(rows))
    return 0


if __name__ == '__main__':
    sys.exit(main())
