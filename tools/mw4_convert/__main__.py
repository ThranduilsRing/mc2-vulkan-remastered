"""py -3 -m tools.mw4_convert info <install> | heights <install> <map> --out <npz> | survey <install>

Read-only on the install. Prints counts only; no game names or bytes are written anywhere.
"""
import argparse
import collections
import sys
from pathlib import Path

from . import heights as hts
from .armature import read_armature
from .erf import parse_mech_part
from .vbd import ENCRYPTED_MARKERS, Encrypted, Vbd, VbdError, open_vbd


def _archives(install):
    root = Path(install) / "RESOURCE"
    if not root.is_dir():
        raise SystemExit("no RESOURCE directory under %s" % install)
    return sorted(root.rglob("*.mw4"))


def _inside(path, install):
    p = Path(path).resolve()
    i = Path(install).resolve()
    return p == i or i in p.parents


def cmd_info(a):
    tot = collections.Counter()
    for f in _archives(a.install):
        v = open_vbd(f)
        c = collections.Counter()
        for e in v.entries:
            c["entries"] += 1
            raw = v.raw(e)
            marker = next((m.decode() for m in ENCRYPTED_MARKERS if raw.startswith(m)), None)
            if marker:
                c[marker] += 1
            elif e.packed == e.size:
                c["stored"] += 1
            else:
                c["lzw"] += 1
        tot.update(c)
        print("%s entries=%d stored=%d lzw=%d secure=%d mektek=%d" % (
            f.relative_to(Path(a.install) / "RESOURCE").as_posix(), c["entries"], c["stored"], c["lzw"],
            c["secure"], c["mektek"]))
    print("TOTAL archives=%d entries=%d stored=%d lzw=%d secure=%d mektek=%d" % (
        len(_archives(a.install)), tot["entries"], tot["stored"], tot["lzw"], tot["secure"], tot["mektek"]))


def _raster_map(install, name):
    v = open_vbd(Path(install) / "RESOURCE" / "MAPS" / (name + ".mw4"))
    return hts.rasterise(hts.collect_triangles(hts.read_map_tiles(v, name)))


def cmd_heights(a):
    if _inside(a.out, a.install):
        raise SystemExit("refused: --out is inside the MW4 install")
    r = _raster_map(a.install, a.map)
    hts.save(a.out, r)
    print("map=%s N=%d side_m=%g holes=%d area_ratio=%.4f err_median_m=%.3f err_p95_m=%.3f err_max_m=%.3f inside=%d" % (
        a.map, r.n, r.side_m, r.holes, r.area_ratio, r.err_median_m, r.err_p95_m, r.err_max_m, int(r.inside.sum())))


def cmd_survey(a):
    ok = 0
    reasons = collections.Counter()
    print("maps: name N holes_inside area_ratio err_median_m")
    for f in sorted((Path(a.install) / "RESOURCE" / "MAPS").glob("*.mw4")):
        try:
            r = _raster_map(a.install, f.stem)
            ok += 1
            print("%s %d %d %.3f %.2f" % (f.stem, r.n, r.holes, r.area_ratio, r.err_median_m))
        except Exception as x:  # noqa: BLE001 - survey reports every failure by reason
            reasons["map: " + type(x).__name__ + ": " + str(x)[:60]] += 1
            print("%s FAIL" % f.stem)
    print("maps rasterised %d" % ok)
    v = open_vbd(Path(a.install) / "RESOURCE" / "textures.mw4")
    sep = chr(92)
    exact = bad = enc = 0
    encs = collections.Counter()
    for e in v.entries:
        low = e.name.lower()
        if not (low.startswith("mechs" + sep) and low.endswith(".erf")):
            continue
        try:
            d = v.read(e)
            if isinstance(d, Encrypted):
                encs[d.marker] += 1
                continue
            parse_mech_part(d)
            exact += 1
        except Exception as x:  # noqa: BLE001
            bad += 1
            reasons["mech: " + type(x).__name__ + ": " + str(x)[:40].split(" at ")[0]] += 1
    print("mech erf exact=%d failed=%d encrypted=%s" % (exact, bad, dict(encs)))
    for k, n in reasons.most_common():
        print("fail %5d %s" % (n, k))


def main(argv=None):
    ap = argparse.ArgumentParser(prog="mw4_convert")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("info")
    p.add_argument("install")
    p.set_defaults(fn=cmd_info)
    p = sub.add_parser("heights")
    p.add_argument("install")
    p.add_argument("map")
    p.add_argument("--out", required=True)
    p.set_defaults(fn=cmd_heights)
    p = sub.add_parser("survey")
    p.add_argument("install")
    p.set_defaults(fn=cmd_survey)
    a = ap.parse_args(argv)
    a.fn(a)


if __name__ == "__main__":
    main()
