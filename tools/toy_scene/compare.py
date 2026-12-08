#!/usr/bin/env python3
"""compare.py -- the equivalence table: per-toggle GPU-ms delta (toggle minus base) of the toy against the game, per pose.

    py -3 tools/toy_scene/compare.py game.json toy.json [--tol 15]

Both inputs are measure.py JSON. The delta is taken on two numbers: the pass that owns the toggle (terrain.patches, shadow, post, ...) and the
frame total (GPU span). A toggle MATCHES when the toy delta is within --tol percent of the game delta (or within 0.05 ms of it for tiny deltas).
"""
import argparse
import json
import sys


def med(res, scope):
    if scope == "total":
        g = res["groups"].get("total")
        return g["median"] if g else None
    s = res["scopes"].get(scope)
    return s["median"] if s else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("game")
    ap.add_argument("toy")
    ap.add_argument("--tol", type=float, default=15.0)
    ap.add_argument("--abs", type=float, default=0.05, help="ms: deltas this close count as a match whatever the percentage")
    a = ap.parse_args()
    g, t = json.load(open(a.game)), json.load(open(a.toy))
    scopes = ("VKIsl.Terrain.Patches", "VKIsl.Post.ShadowResolve", "VKIsl.AA.SMAA1x", "total")
    print(f"{'pose':<11}{'toggle':<14}{'scope':<26}{'game base':>10}{'game d':>9}{'toy base':>10}{'toy d':>9}{'toy/game':>9}  verdict")
    bad = 0
    for pose, gp in g["poses"].items():
        tp = t["poses"].get(pose)
        if not tp:
            continue
        for tog in gp:
            if tog == "base" or tog not in tp:
                continue
            for sc in scopes:
                gb, gt, tb, tt = med(gp["base"], sc), med(gp[tog], sc), med(tp["base"], sc), med(tp[tog], sc)
                if None in (gb, gt, tb, tt):
                    continue
                gd, td = gt - gb, tt - tb
                if abs(gd) < 0.02 and abs(td) < 0.02:
                    continue
                ratio = td / gd if abs(gd) > 1e-6 else float("nan")
                ok = abs(td - gd) <= max(abs(gd) * a.tol / 100.0, a.abs)
                bad += not ok
                print(f"{pose:<11}{tog:<14}{sc:<26}{gb:>10.3f}{gd:>+9.3f}{tb:>10.3f}{td:>+9.3f}{ratio:>9.2f}  {'match' if ok else 'MISMATCH'}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
